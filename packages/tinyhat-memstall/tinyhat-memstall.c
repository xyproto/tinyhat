#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

enum { CHECK_MS = 5000, WARN_EVERY_MS = 120000, MAX_ITEMS = 256, MAX_SHOWN = 3 };
#define MIB (1024LL * 1024)
#define UPPER "/run/tinyhat/rw/upper"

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

struct item {
	char path[1024];
	long long size;
	int dir;
};

static struct item items[MAX_ITEMS], kids[MAX_ITEMS];
static int nitems;
static long long walked;

static long long meminfo(const char *key)
{
	char line[256];
	long long v = -1;
	size_t n = strlen(key);
	FILE *f = fopen("/proc/meminfo", "re");
	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, key, n) && line[n] == ':') {
			v = atoll(line + n + 1) * 1024;
			break;
		}
	if (f)
		fclose(f);
	return v;
}

static int add_size(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
	(void)path;
	(void)ftw;
	if (type == FTW_F)
		walked += (long long)st->st_blocks * 512;
	return 0;
}

static long long du(const char *path)
{
	walked = 0;
	nftw(path, add_size, 16, FTW_PHYS | FTW_MOUNT);
	return walked;
}

static int children(const char *dir, struct item *out, int max)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int n = 0;
	while (d && (e = readdir(d)) && n < max) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (snprintf(out[n].path, sizeof(out[n].path), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name) >= (int)sizeof(out[n].path) ||
		    lstat(out[n].path, &st) != 0)
			continue;
		out[n].dir = S_ISDIR(st.st_mode);
		out[n].size = out[n].dir ? du(out[n].path) : (S_ISREG(st.st_mode) ? (long long)st.st_blocks * 512 : 0);
		if (out[n].size >= MIB)
			n++;
	}
	if (d)
		closedir(d);
	return n;
}

static void add_items(const struct item *from, int n)
{
	for (int i = 0; i < n && nitems < MAX_ITEMS; i++)
		items[nitems++] = from[i];
}

static int ram_mounts(char roots[][256], int max)
{
	char line[4096], mp[256], type[64];
	int n = 0;
	FILE *f = fopen("/proc/self/mountinfo", "re");
	while (f && fgets(line, sizeof(line), f) && n < max) {
		char *dash = strstr(line, " - ");
		if (!dash || sscanf(line, "%*s %*s %*s %*s %255s", mp) != 1 || sscanf(dash + 3, "%63s", type) != 1 || strcmp(type, "tmpfs"))
			continue;
		if (!strcmp(mp, "/run/tinyhat/rw"))
			snprintf(roots[n++], 256, "%s", UPPER);
		else if (!strcmp(mp, "/tmp") || !strcmp(mp, "/dev/shm") || !strncmp(mp, "/run/user/", 10))
			snprintf(roots[n++], 256, "%s", mp);
	}
	if (f)
		fclose(f);
	return n;
}

static void shown_path(const char *path, char *out, size_t size)
{
	const char *p = !strncmp(path, UPPER "/", strlen(UPPER) + 1) ? path + strlen(UPPER) : path;
	if (!strncmp(p, "/home/", 6) && strchr(p + 6, '/'))
		snprintf(out, size, "~%s", strchr(p + 6, '/'));
	else if (!strcmp(p, "/root") || !strncmp(p, "/root/", 6))
		snprintf(out, size, "~%s", p + 5);
	else
		snprintf(out, size, "%s", p);
}

static int container(const char *path)
{
	const char *p = !strncmp(path, UPPER "/", strlen(UPPER) + 1) ? path + strlen(UPPER) : path;
	return !strcmp(p, "/home") || !strcmp(p, "/root") || (!strncmp(p, "/home/", 6) && !strchr(p + 6, '/'));
}

static int biggest(void)
{
	int b = -1;
	for (int i = 0; i < nitems; i++)
		if (b < 0 || items[i].size > items[b].size)
			b = i;
	return b;
}

static void warn_ram(int full)
{
	char roots[16][256], text[1024], name[1100];
	int nroots = ram_mounts(roots, 16), shown = 0;
	size_t len;
	nitems = 0;
	for (int i = 0; i < nroots; i++)
		add_items(kids, children(roots[i], kids, MAX_ITEMS));
	len = (size_t)snprintf(text, sizeof(text), "%s Kept in memory:", full ? "The memory for files is full." : "Memory is almost full.");
	while (shown < MAX_SHOWN && nitems > 0) {
		int b = biggest();
		struct item it = items[b];
		items[b] = items[--nitems];
		if (it.size < 8 * MIB)
			break;
		if (it.dir) {
			int n = children(it.path, kids, MAX_ITEMS), top = -1;
			for (int i = 0; i < n; i++)
				if (top < 0 || kids[i].size > kids[top].size)
					top = i;
			if (top >= 0 && (container(it.path) || (kids[top].dir && kids[top].size * 5 >= it.size * 4))) {
				add_items(kids, n);
				continue;
			}
		}
		shown_path(it.path, name, sizeof(name));
		if (len < sizeof(text))
			len += (size_t)snprintf(text + len, sizeof(text) - len, "%s %s %lld MB", shown ? "," : "", name, (it.size + MIB / 2) / MIB);
		shown++;
	}
	if (!shown)
		return;
	if (len < sizeof(text))
		snprintf(text + len, sizeof(text) - len, ". Delete what you do not need, or restart.");
	fprintf(stderr, "tinyhat-memstall: %s\n", text);
	mkdir("/run/tinyhat", 0755);
	FILE *f = fopen("/run/tinyhat/ram-warning.tmp", "w");
	if (!f)
		return;
	fprintf(f, "%s\n", text);
	if (fclose(f) == 0)
		rename("/run/tinyhat/ram-warning.tmp", "/run/tinyhat/ram-warning");
}

static void check_ram(long long t, long long *next_warn)
{
	char roots[16][256];
	int nroots, full = 0;
	long long total = meminfo("MemTotal"), avail = meminfo("MemAvailable"), files = 0;
	struct statvfs v;
	struct stat st;
	if (t < *next_warn || total <= 0 || avail < 0)
		return;
	nroots = ram_mounts(roots, 16);
	for (int i = 0; i < nroots; i++) {
		const char *m = strcmp(roots[i], UPPER) ? roots[i] : "/run/tinyhat/rw";
		if (statvfs(m, &v) != 0)
			continue;
		long long used = (long long)(v.f_blocks - v.f_bfree) * (long long)v.f_frsize;
		if (m != roots[i]) {
			if (stat("/run/tinyhat/rw/root.sfs", &st) == 0)
				used -= (long long)st.st_blocks * 512;
			full = v.f_blocks > 0 && v.f_bavail * 10 < v.f_blocks;
		}
		files += used > 0 ? used : 0;
	}
	if (full || (avail < (total / 8 > 64 * MIB ? total / 8 : 64 * MIB) && files >= total / 5)) {
		warn_ram(full);
		*next_warn = t + WARN_EVERY_MS;
	}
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
	long long last = 0, quiet_until = 0, next_warn = 0;
	int streak = 0;
	for (;;) {
		struct pollfd p = { .fd = fd, .events = POLLPRI };
		int r = poll(&p, 1, CHECK_MS);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 || (p.revents & (POLLERR | POLLNVAL)))
			return 1;
		long long t = now_ms();
		check_ram(t, &next_warn);
		if (r == 0)
			continue;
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
