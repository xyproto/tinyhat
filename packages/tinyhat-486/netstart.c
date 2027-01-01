#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <glob.h>
#include <poll.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STATE "/run/systemd/netif/state"
#define RESOLV "/run/systemd/resolve/stub-resolv.conf"
#define RESOLVED "/run/systemd/resolve/resolv.conf"
#define CONNECT_MS 25000
#define ANSWER_MS 4000
#define IDLE_MS 20000

extern char **environ;

typedef struct {
	int len, fd, next;
	long long due;
	struct sockaddr_in from;
	unsigned char text[1232];
} Query;

typedef struct {
	struct sockaddr_storage addr;
	socklen_t len;
	char text[INET6_ADDRSTRLEN + 16];
} Server;

static Query queries[32];
static Server servers[4];
static int nservers;

static long long now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static bool exists(const char *pattern)
{
	glob_t g;
	bool found = !glob(pattern, 0, nullptr, &g) && g.gl_pathc;
	globfree(&g);
	return found;
}

static void start(char *unit)
{
	char *argv[] = { "systemctl", "start", "--no-block", unit, nullptr };
	pid_t pid;
	if (!posix_spawnp(&pid, *argv, nullptr, nullptr, argv, environ))
		waitpid(pid, nullptr, 0);
}

static bool parse(char *word, Server *s)
{
	word[strcspn(word, "#%")] = '\0';
	*s = (Server){};
	auto v4 = (struct sockaddr_in *)&s->addr;
	auto v6 = (struct sockaddr_in6 *)&s->addr;
	if (inet_pton(AF_INET, word, &v4->sin_addr) == 1) {
		v4->sin_family = AF_INET;
		v4->sin_port = htons(53);
		s->len = sizeof *v4;
	} else if (inet_pton(AF_INET6, word, &v6->sin6_addr) == 1 && !IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr)) {
		v6->sin6_family = AF_INET6;
		v6->sin6_port = htons(53);
		s->len = sizeof *v6;
	} else {
		return false;
	}
	snprintf(s->text, sizeof s->text, "%s", word);
	return true;
}

static bool ready(void)
{
	char line[1024];
	nservers = 0;
	auto f = fopen(STATE, "re");
	if (!f)
		return false;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "DNS=", 4))
			continue;
		for (auto word = strtok(line + 4, " \n"); word && nservers < 3; word = strtok(nullptr, " \n"))
			nservers += parse(word, &servers[nservers]);
	}
	fclose(f);
	return nservers;
}

static bool save(void)
{
	if (!access(RESOLVED, F_OK))
		return true;
	auto f = fopen(RESOLV ".new", "we");
	if (!f)
		return false;
	for (int i = 0; i < nservers; i++)
		fprintf(f, "nameserver %s\n", servers[i].text);
	if (!nservers)
		fputs("nameserver 127.0.0.53\noptions timeout:10 attempts:3\n", f);
	return !fclose(f) && !rename(RESOLV ".new", RESOLV);
}

static void reject(int sock, Query *q, int code)
{
	int end = 12;
	while (end < q->len && q->text[end])
		end += q->text[end] + 1;
	end += 5;
	if (end <= q->len) {
		q->text[2] = 0x80 | (q->text[2] & 1);
		q->text[3] = 0x80 | code;
		memset(q->text + 6, 0, 6);
		sendto(sock, q->text, end, 0, (struct sockaddr *)&q->from, sizeof q->from);
	}
	if (q->fd >= 0)
		close(q->fd);
	q->len = 0;
}

static bool local(const Query *q)
{
	static const char suffix[] = "\7invalid";
	return memmem(q->text + 12, q->len - 12, suffix, sizeof suffix);
}

static void forward(int sock, Query *q)
{
	if (q->fd >= 0)
		close(q->fd);
	q->fd = -1;
	if (local(q)) {
		reject(sock, q, 3);
		return;
	}
	while (q->next < nservers) {
		auto s = &servers[q->next++];
		q->fd = socket(s->addr.ss_family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (q->fd >= 0 && !connect(q->fd, (struct sockaddr *)&s->addr, s->len)
				&& send(q->fd, q->text, q->len, MSG_NOSIGNAL) == q->len) {
			q->due = now() + ANSWER_MS;
			return;
		}
		if (q->fd >= 0)
			close(q->fd);
		q->fd = -1;
	}
	reject(sock, q, 2);
}

static void receive(int sock)
{
	Query in = { .fd = -1 };
	socklen_t size = sizeof in.from;
	in.len = recvfrom(sock, in.text, sizeof in.text, MSG_DONTWAIT, (struct sockaddr *)&in.from, &size);
	if (in.len < 17 || in.text[2] & 0x80)
		return;
	Query *free = nullptr;
	for (auto q = queries; q < queries + 32; q++) {
		if (!q->len)
			free = free ? free : q;
		else if (q->from.sin_port == in.from.sin_port && !memcmp(q->text, in.text, 2))
			return;
	}
	if (free)
		*free = in;
	else
		reject(sock, &in, 2);
}

static void answer(int sock, Query *q)
{
	unsigned char text[4096];
	auto got = recv(q->fd, text, sizeof text, MSG_DONTWAIT);
	if (got < 0 && errno != EAGAIN)
		q->due = 0;
	if (got < 12 || memcmp(text, q->text, 2))
		return;
	sendto(sock, text, got, 0, (struct sockaddr *)&q->from, sizeof q->from);
	close(q->fd);
	q->len = 0;
}

static int serve(int sock)
{
	bool wireless = exists("/sys/class/net/*/wireless")
		&& (exists("/var/lib/iwd/*.psk") || exists("/var/lib/iwd/*.open") || exists("/var/lib/iwd/*.8021x"));
	bool card = exists("/sys/class/net/*/device");
	bool up = ready();
	if (card && access(STATE, F_OK))
		start("systemd-networkd.service");
	if (card && wireless)
		start("iwd.service");
	auto first = now(), last = first;
	while (now() - last < IDLE_MS) {
		struct pollfd fds[33] = { { .fd = sock, .events = POLLIN } };
		for (int i = 0; i < 32; i++)
			fds[i + 1] = (struct pollfd){ .fd = queries[i].len ? queries[i].fd : -1, .events = POLLIN };
		poll(fds, 33, up ? 500 : 200);
		for (int i = 0; i < 32; i++)
			if (fds[i + 1].revents)
				answer(sock, &queries[i]);
		if (fds->revents) {
			receive(sock);
			last = now();
		}
		if (!up && ready())
			up = save();
		bool waiting = card && now() - first < CONNECT_MS;
		for (auto q = queries; q < queries + 32; q++) {
			if (!q->len)
				continue;
			last = now();
			if (up && (q->fd < 0 || last >= q->due))
				forward(sock, q);
			else if (!up && !waiting)
				reject(sock, q, 2);
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--save"))
		return ready(), !save();
	auto n = getenv("LISTEN_FDS");
	if (!n || strcmp(n, "1")) {
		fputs("tinyhat-netstart is started by tinyhat-netstart.socket\n", stderr);
		return 1;
	}
	unsetenv("LISTEN_FDS");
	return serve(3);
}
