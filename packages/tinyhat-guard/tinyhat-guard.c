#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_tables.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netlink.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

enum { MAXFAILS = 5, WINDOW = 600, FORGET = 7 * 86400, TRACKED = 64, SCANTIME = 600, MAXFILES = 256, POLL = 15 };

static const char statedir[] = "/run/tinyhat-guard";
static const int blocktimes[] = { 600, 3600, 86400 };

struct source {
	char addr[INET6_ADDRSTRLEN];
	int fails, strikes;
	time_t first, last, until;
};

static bool canonical(const char *in, char out[INET6_ADDRSTRLEN], bool *six)
{
	struct in6_addr a6;
	struct in_addr a4;
	if (!strncasecmp(in, "::ffff:", 7) && strchr(in, '.'))
		in += 7;
	*six = false;
	if (inet_pton(AF_INET, in, &a4) == 1)
		return inet_ntop(AF_INET, &a4, out, INET6_ADDRSTRLEN);
	*six = true;
	return inet_pton(AF_INET6, in, &a6) == 1 && inet_ntop(AF_INET6, &a6, out, INET6_ADDRSTRLEN);
}

static void network(const char *addr, bool six, char out[INET6_ADDRSTRLEN])
{
	struct in6_addr a;
	snprintf(out, INET6_ADDRSTRLEN, "%s", addr);
	if (!six || inet_pton(AF_INET6, addr, &a) != 1 || IN6_IS_ADDR_LINKLOCAL(&a))
		return;
	memset(a.s6_addr + 8, 0, 8);
	inet_ntop(AF_INET6, &a, out, INET6_ADDRSTRLEN);
}

static int nft(const char *verb, const char *name, const char *addr, bool six, int seconds)
{
	char set[32], elem[INET6_ADDRSTRLEN + 40];
	posix_spawn_file_actions_t fa;
	pid_t pid;
	int status = -1;
	snprintf(set, sizeof set, "%s%s", name, six ? "6" : "");
	if (seconds)
		snprintf(elem, sizeof elem, "{ %s timeout %ds }", addr, seconds);
	else
		snprintf(elem, sizeof elem, "{ %s }", addr);
	char *argv[] = { "/usr/bin/nft", (char *)verb, "element", "inet", "tinyhat", set, elem, nullptr };
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	if (!posix_spawn(&pid, argv[0], &fa, nullptr, argv, environ))
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	posix_spawn_file_actions_destroy(&fa);
	return status;
}

static int prune(void)
{
	auto d = opendir(statedir);
	struct dirent *e;
	int n = 0;
	auto now = time(nullptr);
	if (!d)
		return 0;
	while ((e = readdir(d))) {
		struct stat st;
		if (*e->d_name == '.')
			continue;
		if (!fstatat(dirfd(d), e->d_name, &st, 0) && st.st_mtime <= now)
			unlinkat(dirfd(d), e->d_name, 0);
		else
			n++;
	}
	closedir(d);
	return n;
}

static bool known(const char *kind, const char *addr)
{
	char path[128];
	struct stat st;
	snprintf(path, sizeof path, "%s/%s-%s", statedir, kind, addr);
	return !stat(path, &st) && st.st_mtime > time(nullptr);
}

static void record(const char *kind, const char *addr, time_t until, bool blocked)
{
	char path[128], tmp[64];
	struct timespec times[2] = { { .tv_sec = until }, { .tv_sec = until } };
	mkdir(statedir, 0755);
	if (prune() >= MAXFILES)
		return;
	snprintf(path, sizeof path, "%s/%s-%s", statedir, kind, addr);
	snprintf(tmp, sizeof tmp, "%s/.new-%s", statedir, kind);
	auto f = fopen(tmp, "we");
	if (!f)
		return;
	fprintf(f, "%lld %d\n", (long long)time(nullptr), blocked);
	fflush(f);
	futimens(fileno(f), times);
	fclose(f);
	chmod(tmp, 0644);
	rename(tmp, path);
}

static struct source *source(const char *addr)
{
	static struct source sources[TRACKED];
	auto now = time(nullptr);
	auto oldest = sources;
	for (auto s = sources; s < sources + TRACKED; s++) {
		if (!strcmp(s->addr, addr))
			return s;
		if (s->last < oldest->last)
			oldest = s;
	}
	*oldest = (struct source){ .first = now };
	snprintf(oldest->addr, sizeof oldest->addr, "%s", addr);
	return oldest;
}

static void sshline(char *line)
{
	static const char *const failures[] = { "Bad password attempt for ", "Too-long password attempt for ",
		"Login attempt for nonexistent user from ", "Login attempt with wrong user ", "Pubkey auth bad signature for " };
	char addr[INET6_ADDRSTRLEN], net[INET6_ADDRSTRLEN];
	bool failed = false, six;
	for (size_t i = 0; i < sizeof failures / sizeof *failures; i++)
		failed |= !strncmp(line, failures[i], strlen(failures[i]));
	bool ok = !failed && (!strncmp(line, "Password auth succeeded for ", 28) || !strncmp(line, "Pubkey auth succeeded for ", 26));
	if (!failed && !ok)
		return;
	char *from = nullptr;
	for (char *p = line; (p = strstr(p, " from ")); p++)
		from = p + 6;
	if (!from)
		return;
	from[strcspn(from, ", \n")] = '\0';
	char *port = strrchr(from, ':');
	if (!port)
		return;
	*port = '\0';
	if (*from == '[' && port[-1] == ']') {
		port[-1] = '\0';
		from++;
	}
	from[strcspn(from, "%")] = '\0';
	if (!canonical(from, addr, &six) || !strncmp(addr, "127.", 4) || !strcmp(addr, "::1"))
		return;
	network(addr, six, net);
	auto s = source(net);
	auto now = time(nullptr);
	if (ok) {
		s->fails = s->strikes = 0;
		return;
	}
	if (now - s->last > FORGET)
		s->strikes = 0;
	if (now - s->first > WINDOW) {
		s->first = now;
		s->fails = 0;
	}
	s->last = now;
	if (now < s->until || ++s->fails < MAXFAILS)
		return;
	int seconds = blocktimes[s->strikes];
	if (s->strikes < (int)(sizeof blocktimes / sizeof *blocktimes) - 1)
		s->strikes++;
	bool blocked = !nft("add", "ssh_blocked", net, six, seconds);
	fprintf(stderr, blocked ? "%s is blocked for %d minutes after %d failed logins\n" : "%s could not be blocked for %d minutes after %d failed logins\n",
		net, seconds / 60, s->fails);
	record("ssh", net, now + seconds, blocked);
	s->until = now + seconds;
	s->fails = 0;
}

static pid_t child;

static void forward(int sig)
{
	if (child > 0)
		kill(child, sig);
}

static int ssh(char **argv)
{
	int fds[2], status = 0;
	char line[1024];
	if (pipe2(fds, O_CLOEXEC))
		return 1;
	sigset_t all, old;
	sigfillset(&all);
	sigprocmask(SIG_BLOCK, &all, &old);
	child = fork();
	if (child < 0)
		return 1;
	if (!child) {
		sigprocmask(SIG_SETMASK, &old, nullptr);
		dup2(fds[1], STDERR_FILENO);
		execv(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	signal(SIGTERM, forward);
	signal(SIGINT, forward);
	signal(SIGHUP, forward);
	sigprocmask(SIG_SETMASK, &old, nullptr);
	auto in = fdopen(fds[0], "r");
	if (!in)
		return 1;
	while (fgets(line, sizeof line, in)) {
		int skip = 0;
		char *text = line;
		if (sscanf(line, "[%*d] %*3s %*d %*d:%*d:%*d %n", &skip) == 0 && skip > 0)
			text += skip;
		fputs(text, stderr);
		sshline(text);
	}
	while (waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 0;
}

static void putattr(struct nlmsghdr *h, int type, const char *text)
{
	auto a = (struct nlattr *)((char *)h + NLMSG_ALIGN(h->nlmsg_len));
	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + strlen(text) + 1;
	strcpy((char *)a + NLA_HDRLEN, text);
	h->nlmsg_len = NLMSG_ALIGN(h->nlmsg_len) + NLA_ALIGN(a->nla_len);
}

static struct nlattr *attr(void *data, int len, int type)
{
	for (auto a = (struct nlattr *)data; len >= NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= len;) {
		if ((a->nla_type & NLA_TYPE_MASK) == type)
			return a;
		int step = NLA_ALIGN(a->nla_len);
		len -= step;
		a = (struct nlattr *)((char *)a + step);
	}
	return nullptr;
}

#define DATA(a) ((char *)(a) + NLA_HDRLEN)
#define SIZE(a) ((a)->nla_len - NLA_HDRLEN)

static void element(struct nlattr *e, int family)
{
	char addr[INET6_ADDRSTRLEN];
	auto key = attr(DATA(e), SIZE(e), NFTA_SET_ELEM_KEY);
	auto value = key ? attr(DATA(key), SIZE(key), NFTA_DATA_VALUE) : nullptr;
	if (!value || SIZE(value) < (family == AF_INET ? 4 : 16) || !inet_ntop(family, DATA(value), addr, sizeof addr) || known("scan", addr))
		return;
	fprintf(stderr, "%s is scanning the ports\n", addr);
	record("scan", addr, time(nullptr) + SCANTIME, false);
}

static void scanners(int fd, const char *set, int family)
{
	alignas(struct nlmsghdr) char buf[8192] = "";
	auto h = (struct nlmsghdr *)buf;
	h->nlmsg_len = NLMSG_LENGTH(sizeof(struct nfgenmsg));
	h->nlmsg_type = NFNL_SUBSYS_NFTABLES << 8 | NFT_MSG_GETSETELEM;
	h->nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	((struct nfgenmsg *)NLMSG_DATA(h))->nfgen_family = NFPROTO_INET;
	putattr(h, NFTA_SET_ELEM_LIST_TABLE, "tinyhat");
	putattr(h, NFTA_SET_ELEM_LIST_SET, set);
	if (send(fd, buf, h->nlmsg_len, 0) < 0)
		return;
	for (;;) {
		int got = recv(fd, buf, sizeof buf, 0);
		if (got <= 0)
			return;
		unsigned len = got;
		for (h = (struct nlmsghdr *)buf; NLMSG_OK(h, len); h = NLMSG_NEXT(h, len)) {
			if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR)
				return;
			int skip = NLMSG_LENGTH(sizeof(struct nfgenmsg));
			auto list = attr((char *)h + skip, h->nlmsg_len - skip, NFTA_SET_ELEM_LIST_ELEMENTS);
			if (!list)
				continue;
			int left = SIZE(list);
			for (auto e = (struct nlattr *)DATA(list); left >= NLA_HDRLEN && e->nla_len >= NLA_HDRLEN && e->nla_len <= left;) {
				element(e, family);
				int step = NLA_ALIGN(e->nla_len);
				left -= step;
				e = (struct nlattr *)((char *)e + step);
			}
		}
	}
}

static int watch(void)
{
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_NETFILTER);
	struct timeval wait = { .tv_sec = 2 };
	if (fd < 0)
		return 1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
	for (;; sleep(POLL)) {
		scanners(fd, "scanners", AF_INET);
		scanners(fd, "scanners6", AF_INET6);
	}
}

static int unblock(const char *in)
{
	char addr[INET6_ADDRSTRLEN], path[128];
	bool six;
	if (!canonical(in, addr, &six))
		return 2;
	int status = known("ssh", addr) ? nft("delete", "ssh_blocked", addr, six, 0) : 0;
	nft("delete", "scanners", addr, six, 0);
	snprintf(path, sizeof path, "%s/ssh-%s", statedir, addr);
	unlink(path);
	snprintf(path, sizeof path, "%s/scan-%s", statedir, addr);
	unlink(path);
	return status ? 1 : 0;
}

int main(int argc, char **argv)
{
	setvbuf(stderr, nullptr, _IOLBF, 512);
	if (argc == 2 && !strcmp(argv[1], "--watch"))
		return watch();
	if (argc > 2 && !strcmp(argv[1], "--ssh"))
		return ssh(argv + 2);
	if (argc == 3 && !strcmp(argv[1], "--unblock"))
		return unblock(argv[2]);
	fprintf(stderr, "usage: tinyhat-guard --watch | --ssh COMMAND [ARG]... | --unblock ADDRESS\n");
	return 2;
}
