#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { STALL_US = 1500000, WINDOW_US = 2000000, STREAK = 5, GAP_MS = 3000, COOLDOWN_MS = 10000, PREFER_BONUS = 300, MIN_SHARE = 50 };

static regex_t avoid, prefer;
static int have_avoid, have_prefer;

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int quoted_arg(const char *text, const char *flag, char *out, size_t size)
{
	const char *p = strstr(text, flag);
	if (!p)
		return 0;
	p += strlen(flag);
	while (*p == ' ' || *p == '=')
		p++;
	char quote = *p == '\'' || *p == '"' ? *p++ : ' ';
	size_t n = 0;
	while (*p && *p != quote && *p != '\n' && n + 1 < size)
		out[n++] = *p++;
	out[n] = '\0';
	return n > 0;
}

static void load_lists(void)
{
	char text[4096], re[1024];
	FILE *f = fopen("/etc/default/earlyoom", "r");
	size_t n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
	if (f)
		fclose(f);
	text[n] = '\0';
	if (quoted_arg(text, "--avoid", re, sizeof(re)))
		have_avoid = !regcomp(&avoid, re, REG_EXTENDED | REG_NOSUB);
	if (quoted_arg(text, "--prefer", re, sizeof(re)))
		have_prefer = !regcomp(&prefer, re, REG_EXTENDED | REG_NOSUB);
}

static int read_text(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

static int is_kthread(pid_t pid)
{
	char path[64], buf[1024];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
	if (read_text(path, buf, sizeof(buf)) <= 0)
		return 1;
	char *p = strrchr(buf, ')');
	unsigned long flags = 0;
	if (!p || sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %lu", &flags) != 1)
		return 1;
	return (flags & 0x00200000) != 0;
}

static long mem_kb(const char *path, const char *key1, const char *key2)
{
	char buf[4096];
	long total = 0;
	if (read_text(path, buf, sizeof(buf)) <= 0)
		return -1;
	for (char *line = buf; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
		if (!strncmp(line, key1, strlen(key1)))
			total += atol(line + strlen(key1));
		else if (key2 && !strncmp(line, key2, strlen(key2)))
			total += atol(line + strlen(key2));
	return total;
}

static pid_t pick(char *name, size_t size)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	pid_t best = 0, self = getpid();
	long bestscore = 0, ram = mem_kb("/proc/meminfo", "MemTotal:", NULL);
	if (ram <= 0)
		ram = 1;
	while (d && (e = readdir(d))) {
		char path[64], buf[64], comm[64];
		pid_t pid = (pid_t)atoi(e->d_name);
		if (pid <= 1 || pid == self || !isdigit((unsigned char)e->d_name[0]))
			continue;
		snprintf(path, sizeof(path), "/proc/%d/oom_score_adj", (int)pid);
		if (read_text(path, buf, sizeof(buf)) <= 0)
			continue;
		int adj = atoi(buf);
		if (adj == -1000)
			continue;
		snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
		long used = mem_kb(path, "VmRSS:", "VmSwap:");
		long score = used * 1000 / ram;
		if (score < MIN_SHARE)
			continue;
		score += adj;
		snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
		if (read_text(path, comm, sizeof(comm)) <= 0)
			continue;
		comm[strcspn(comm, "\n")] = '\0';
		if (is_kthread(pid) || (have_avoid && !regexec(&avoid, comm, 0, NULL, 0)))
			continue;
		if (have_prefer && !regexec(&prefer, comm, 0, NULL, 0))
			score += PREFER_BONUS;
		if (score > bestscore) {
			bestscore = score;
			best = pid;
			snprintf(name, size, "%s", comm);
		}
	}
	if (d)
		closedir(d);
	return best;
}

static void notice(const char *name)
{
	mkdir("/run/earlyoom", 0755);
	FILE *f = fopen("/run/earlyoom/killed.tmp", "w");
	if (!f)
		return;
	fprintf(f, "%s\n", name);
	if (fclose(f) == 0)
		rename("/run/earlyoom/killed.tmp", "/run/earlyoom/killed");
}

int main(void)
{
	char trigger[64];
	int fd = open("/proc/pressure/memory", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "tinyhat-memstall: /proc/pressure/memory: %s\n", strerror(errno));
		return 1;
	}
	int len = snprintf(trigger, sizeof(trigger), "full %d %d", STALL_US, WINDOW_US);
	if (write(fd, trigger, (size_t)len + 1) < 0) {
		fprintf(stderr, "tinyhat-memstall: could not set the PSI trigger: %s\n", strerror(errno));
		return 1;
	}
	load_lists();
	long long last = 0, quiet_until = 0;
	int streak = 0;
	for (;;) {
		struct pollfd p = { .fd = fd, .events = POLLPRI };
		int r = poll(&p, 1, -1);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 || (p.revents & (POLLERR | POLLNVAL)))
			return 1;
		long long t = now_ms();
		if (t < quiet_until)
			continue;
		streak = t - last <= GAP_MS ? streak + 1 : 1;
		last = t;
		if (streak < STREAK)
			continue;
		char name[64] = "A program";
		pid_t pid = pick(name, sizeof(name));
		streak = 0;
		quiet_until = t + COOLDOWN_MS;
		if (pid <= 0 || kill(pid, SIGKILL) != 0)
			continue;
		fprintf(stderr, "tinyhat-memstall: memory stalled for %d s, killed %s (%d)\n",
			STREAK * WINDOW_US / 1000000, name, (int)pid);
		notice(name);
	}
}
