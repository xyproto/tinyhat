#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <ifaddrs.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/param.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { INTERVAL = 37, SILENTINTERVAL = 5 };

extern char **environ;

static char pidfile[512];

static const char *clockformats[] = { "%Y-%m-%d %H:%M", "%H:%M", "%Y-%m-%d", "%Y-%m-%d %-I:%M@", "%-I:%M@" };
static const int clockcycle[] = { 0, 3, 1, 4, 2 };
enum { CLOCKS = sizeof clockformats / sizeof *clockformats };

static void clockpath(char *path, size_t size)
{
	auto state = getenv("XDG_STATE_HOME");
	if (state && *state)
		snprintf(path, size, "%s/tinyhat/clock", state);
	else
		snprintf(path, size, "%s/.local/state/tinyhat/clock", getenv("HOME") ? getenv("HOME") : "/tmp");
}

static bool compactscreen(void)
{
	char path[600], kind[8] = "";
	auto run = getenv("XDG_RUNTIME_DIR");
	snprintf(path, sizeof path, "%s/tinyhat/state/display", run ? run : "/tmp");
	auto f = fopen(path, "r");
	if (!f)
		return false;
	bool compact = fscanf(f, "%*d %*d %7s", kind) == 1 && (!strcmp(kind, "small") || !strcmp(kind, "medium"));
	fclose(f);
	return compact;
}

static bool uses12h(const char *cc)
{
	static const char *const list[] = { "US", "CA", "AU", "NZ", "IN", "PK", "BD", "PH", "MY", "EG", "SA", "CO" };
	for (size_t i = 0; i < sizeof list / sizeof *list; i++)
		if (!strncmp(cc, list[i], 2))
			return true;
	return false;
}

static bool ampm(void)
{
	static char seen[256];
	static bool result;
	static const char *const vars[] = { "LC_ALL", "LC_TIME", "LANG" };
	for (size_t i = 0; i < sizeof vars / sizeof *vars; i++) {
		auto v = getenv(vars[i]);
		auto cc = v && *v ? strchr(v, '_') : nullptr;
		if (cc)
			return uses12h(cc + 1);
	}
	char link[256] = "", line[512], cc[8], zone[128];
	ssize_t n = readlink("/etc/localtime", link, sizeof link - 1);
	link[n > 0 ? n : 0] = '\0';
	auto name = strstr(link, "zoneinfo/");
	if (name && *seen && !strcmp(seen, name))
		return result;
	auto f = name ? fopen("/usr/share/zoneinfo/zone.tab", "r") : nullptr;
	if (f) {
		bool found = false;
		while (!found && fgets(line, sizeof line, f))
			found = *line != '#' && sscanf(line, "%7s %*s %127s", cc, zone) == 2 && !strcmp(zone, name + 9);
		fclose(f);
		if (found) {
			snprintf(seen, sizeof seen, "%s", name);
			return result = uses12h(cc);
		}
	}
	auto cfg = getenv("XDG_CONFIG_HOME"), home = getenv("HOME");
	if (cfg && *cfg)
		snprintf(line, sizeof line, "%s/tinyhat/keyboard", cfg);
	else
		snprintf(line, sizeof line, "%s/.config/tinyhat/keyboard", home ? home : "");
	if (!(f = fopen(line, "r")))
		return false;
	bool us = fscanf(f, "%7s", cc) == 1 && !strcmp(cc, "us");
	fclose(f);
	return us;
}

static int clockmode(void)
{
	char path[600];
	int mode = !compactscreen() ? 0 : ampm() ? 4 : 1;
	int fallback = mode;
	clockpath(path, sizeof path);
	auto f = fopen(path, "r");
	if (f) {
		if (fscanf(f, "%d", &mode) != 1)
			mode = fallback;
		fclose(f);
	}
	return mode >= 0 && mode < CLOCKS ? mode : fallback;
}

static void nextclockmode(void)
{
	char path[600];
	int mode = clockmode(), at = 0;
	while (at < CLOCKS - 1 && clockcycle[at] != mode)
		at++;
	mode = clockcycle[(at + 1) % CLOCKS];
	clockpath(path, sizeof path);
	for (char *s = path + 1; (s = strchr(s, '/')); s++) {
		*s = '\0';
		mkdir(path, 0755);
		*s = '/';
	}
	auto f = fopen(path, "w");
	if (f) {
		fprintf(f, "%d\n", mode);
		fclose(f);
	}
}

static bool running(const char *name)
{
	auto proc = opendir("/proc");
	if (!proc)
		return false;
	bool found = false;
	for (struct dirent *e; !found && (e = readdir(proc));) {
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		char path[300], comm[64] = "";
		snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
		auto f = fopen(path, "r");
		if (!f)
			continue;
		if (fgets(comm, sizeof comm, f))
			comm[strcspn(comm, "\n")] = '\0';
		fclose(f);
		found = !strcmp(comm, name);
	}
	closedir(proc);
	return found;
}

static bool mounted(const char *dir)
{
	auto f = fopen("/proc/self/mountinfo", "r");
	if (!f)
		return false;
	char line[4096], target[4096];
	bool found = false;
	while (!found && fgets(line, sizeof line, f))
		found = sscanf(line, "%*s %*s %*s %*s %4095s", target) == 1 && !strcmp(target, dir);
	fclose(f);
	return found;
}

static bool run(char *out, size_t size, char *const argv[])
{
	int fd[2];
	if (pipe2(fd, O_CLOEXEC))
		return false;
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t attr;
	sigset_t none;
	sigemptyset(&none);
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fd[1], STDOUT_FILENO);
	posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawnattr_init(&attr);
	posix_spawnattr_setsigmask(&attr, &none);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
	pid_t pid;
	int err = posix_spawnp(&pid, argv[0], &fa, &attr, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&attr);
	close(fd[1]);
	size_t len = 0;
	if (!err) {
		for (ssize_t n; len + 1 < size && (n = read(fd[0], out + len, size - len - 1)) != 0;) {
			if (n > 0)
				len += n;
			else if (errno != EINTR)
				break;
		}
	}
	close(fd[0]);
	out[len] = '\0';
	int status = 0;
	if (!err)
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	return !err && WIFEXITED(status) && !WEXITSTATUS(status);
}

static void trim(char *s)
{
	auto start = s;
	while (isspace((unsigned char)*start))
		start++;
	memmove(s, start, strlen(start) + 1);
	for (auto end = s + strlen(s); end > s && isspace((unsigned char)end[-1]);)
		*--end = '\0';
}

static void strip_escapes(char *s)
{
	auto out = s;
	for (auto in = s; *in;) {
		if (*in == '\033') {
			for (in++; *in && !isalpha((unsigned char)*in); in++)
				;
			if (*in)
				in++;
		} else {
			*out++ = *in++;
		}
	}
	*out = '\0';
}

static void wifi(char *out, size_t size, char *ip, size_t ipsize)
{
	*out = '\0';
	*ip = '\0';
	if (!running("iwd"))
		return;
	glob_t g;
	if (glob("/sys/class/net/*/wireless", 0, nullptr, &g))
		return;
	for (size_t i = 0; i < g.gl_pathc && !*out; i++) {
		char dev[256], text[8192];
		snprintf(dev, sizeof dev, "%.*s", (int)(strrchr(g.gl_pathv[i], '/') - g.gl_pathv[i]), g.gl_pathv[i]);
		char *argv[] = { "iwctl", "station", strrchr(dev, '/') + 1, "show", nullptr };
		if (!run(text, sizeof text, argv))
			continue;
		strip_escapes(text);
		for (auto line = strtok(text, "\n"); line; line = strtok(nullptr, "\n")) {
			auto key = strstr(line, "Connected network");
			if (key) {
				snprintf(out, size, "%s", key + strlen("Connected network"));
				trim(out);
			}
			key = strstr(line, "IPv4 address");
			if (key) {
				snprintf(ip, ipsize, "%s", key + strlen("IPv4 address"));
				trim(ip);
			}
		}
	}
	globfree(&g);
}

static bool online(char *dev, size_t size)
{
	char line[256], iface[64], dest[64];
	bool found = false;
	auto f = fopen("/proc/net/route", "r");
	if (f) {
		while (!found && fgets(line, sizeof line, f))
			found = sscanf(line, "%63s %63s", iface, dest) == 2 && !strcmp(dest, "00000000");
		fclose(f);
	}
	f = found ? nullptr : fopen("/proc/net/ipv6_route", "r");
	if (f) {
		while (!found && fgets(line, sizeof line, f))
			found = !strncmp(line, "00000000000000000000000000000000 00 ", 36) && !strstr(line, " lo\n")
				&& sscanf(strrchr(line, ' '), "%63s", iface) == 1;
		fclose(f);
	}
	if (dev)
		snprintf(dev, size, "%s", found ? iface : "");
	return found;
}

static in_addr_t gateway()
{
	char line[256];
	in_addr_t addr = 0;
	auto f = fopen("/proc/net/route", "r");
	if (!f)
		return 0;
	while (!addr && fgets(line, sizeof line, f)) {
		unsigned dest, gw;
		if (sscanf(line, "%*s %x %x", &dest, &gw) == 2 && !dest)
			addr = gw;
	}
	fclose(f);
	return addr;
}

static void nudge(in_addr_t addr)
{
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(9), .sin_addr.s_addr = addr };
	int fd = addr ? socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0) : -1;
	if (fd < 0)
		return;
	sendto(fd, "", 0, 0, (struct sockaddr *)&to, sizeof to);
	close(fd);
}

static bool netchanged(int netfd, in_addr_t router, bool *silent)
{
	alignas(struct nlmsghdr) char buf[8192];
	bool changed = false;
	ssize_t got;
	while ((got = recv(netfd, buf, sizeof buf, 0)) > 0) {
		int len = got;
		for (auto h = (struct nlmsghdr *)buf; NLMSG_OK(h, len); h = NLMSG_NEXT(h, len)) {
			if (h->nlmsg_type != RTM_NEWNEIGH && h->nlmsg_type != RTM_DELNEIGH) {
				changed = true;
				continue;
			}
			auto n = (struct ndmsg *)NLMSG_DATA(h);
			int left = NLMSG_PAYLOAD(h, sizeof *n);
			if (h->nlmsg_type == RTM_DELNEIGH || n->ndm_family != AF_INET || !(n->ndm_state & (NUD_FAILED | NUD_REACHABLE)))
				continue;
			for (auto a = (struct rtattr *)((char *)n + NLMSG_ALIGN(sizeof *n)); RTA_OK(a, left); a = RTA_NEXT(a, left)) {
				bool failed = n->ndm_state & NUD_FAILED;
				if (a->rta_type == NDA_DST && RTA_PAYLOAD(a) == sizeof router && !memcmp(RTA_DATA(a), &router, sizeof router)
						&& failed != *silent) {
					*silent = failed;
					changed = true;
				}
			}
		}
	}
	return changed;
}

static bool netattr(const char *dev, const char *attr)
{
	char path[128];
	snprintf(path, sizeof path, "/sys/class/net/%s/%s", dev, attr);
	return !access(path, F_OK);
}

static bool cable(char *dev, size_t size)
{
	char line[256], iface[64], dest[64];
	bool found = false;
	auto f = fopen("/proc/net/route", "r");
	if (!f)
		return false;
	while (!found && fgets(line, sizeof line, f))
		found = sscanf(line, "%63s %63s", iface, dest) == 2 && !strcmp(dest, "00000000")
			&& netattr(iface, "device") && !netattr(iface, "wireless");
	fclose(f);
	if (found)
		snprintf(dev, size, "%s", iface);
	return found;
}

static bool radio()
{
	glob_t g;
	bool up = false;
	if (glob("/sys/class/net/*/wireless", 0, nullptr, &g))
		return false;
	for (size_t i = 0; i < g.gl_pathc && !up; i++) {
		char path[256], state[16] = "";
		snprintf(path, sizeof path, "%.*s/operstate", (int)(strrchr(g.gl_pathv[i], '/') - g.gl_pathv[i]), g.gl_pathv[i]);
		auto f = fopen(path, "r");
		if (!f)
			continue;
		up = fgets(state, sizeof state, f) && !strncmp(state, "up", 2);
		fclose(f);
	}
	globfree(&g);
	return up;
}

static void address(const char *dev, char *ip, size_t size)
{
	struct ifaddrs *all;
	snprintf(ip, size, "-");
	if (getifaddrs(&all))
		return;
	for (auto a = all; a; a = a->ifa_next)
		if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && !strcmp(a->ifa_name, dev)) {
			inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, size);
			break;
		}
	freeifaddrs(all);
}

static void volumefile(char *path, size_t size)
{
	auto state = getenv("XDG_STATE_HOME");
	auto home = getenv("HOME");
	if (state && *state == '/')
		snprintf(path, size, "%s/tinyhat/volume", state);
	else
		snprintf(path, size, "%s/.local/state/tinyhat/volume", home ? home : "");
}

static void savevolume(const char *path, const char *text)
{
	char old[32] = "", dir[512], tmp[520];
	auto f = fopen(path, "r");
	if (f) {
		if (fgets(old, sizeof old, f))
			old[strcspn(old, "\n")] = '\0';
		fclose(f);
	}
	if (!strcmp(old, text))
		return;
	snprintf(dir, sizeof dir, "%s", path);
	for (auto p = dir + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(dir, 0755);
			*p = '/';
		}
	}
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	f = fopen(tmp, "w");
	if (!f)
		return;
	bool ok = fprintf(f, "%s\n", text) > 0;
	if (fclose(f) || !ok || rename(tmp, path))
		unlink(tmp);
}

// The volume from wpctl, or with cached set (after tinyhat-volume has just written it) from the volume file only,
// since every wpctl run makes PipeWire send its whole registry, which can make audio stutter on a slow PC
static void volume(char *out, size_t size, bool cached)
{
	char text[256], path[512];
	double v;
	char *argv[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", nullptr };
	glob_t cards;
	volumefile(path, sizeof path);
	*out = '\0';
	if (glob("/sys/class/sound/card*", 0, nullptr, &cards))
		return;
	globfree(&cards);
	if (!cached && running("pipewire") && running("wireplumber") && run(text, sizeof text, argv) &&
		sscanf(text, "Volume: %lf", &v) == 1) {
		snprintf(out, size, "%c %d%%", strstr(text, "[MUTED]") ? 'M' : 'V', (int)(v * 100 + 0.5));
		savevolume(path, out);
		return;
	}
	auto f = fopen(path, "r");
	if (f) {
		if (fgets(out, size, f))
			out[strcspn(out, "\n")] = '\0';
		fclose(f);
	}
	if (!*out)
		snprintf(out, size, "V 40%%");
}

static bool readint(const char *path, int *out)
{
	auto f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = fscanf(f, "%d", out) == 1;
	fclose(f);
	return ok;
}

enum { MAXBAT = 8, BATNAME = 64 };

static bool supplyattr(const char *name, const char *attr, char *out, size_t size)
{
	char path[600];
	snprintf(path, sizeof path, "/sys/class/power_supply/%s/%s", name, attr);
	auto f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = fgets(out, size, f) != nullptr;
	fclose(f);
	if (ok)
		out[strcspn(out, "\n")] = '\0';
	return ok;
}

static int namecmp(const void *a, const void *b)
{
	return strcmp(a, b);
}

static int batteries(char names[MAXBAT][BATNAME])
{
	auto d = opendir("/sys/class/power_supply");
	if (!d)
		return 0;
	int n = 0;
	for (struct dirent *e; n < MAXBAT && (e = readdir(d));) {
		char text[32];
		if (*e->d_name == '.' || strlen(e->d_name) >= BATNAME)
			continue;
		if (!supplyattr(e->d_name, "type", text, sizeof text) || strcmp(text, "Battery"))
			continue;
		if (supplyattr(e->d_name, "scope", text, sizeof text) && !strcmp(text, "Device"))
			continue;
		strcpy(names[n++], e->d_name);
	}
	closedir(d);
	qsort(names, n, BATNAME, namecmp);
	return n;
}

// True when a battery is charging or full, or a charger is connected
static bool charging(void)
{
	char names[MAXBAT][BATNAME];
	glob_t g;
	bool yes = false;
	auto n = batteries(names);
	for (int i = 0; i < n && !yes; i++) {
		char text[32];
		if (supplyattr(names[i], "status", text, sizeof text))
			yes = !strcmp(text, "Charging") || !strcmp(text, "Full");
	}
	if (!yes && !glob("/sys/class/power_supply/*/online", 0, nullptr, &g)) {
		for (size_t i = 0; i < g.gl_pathc && !yes; i++) {
			char type[512];
			int online;
			snprintf(type, sizeof type, "%.*stype", (int)(strrchr(g.gl_pathv[i], '/') + 1 - g.gl_pathv[i]), g.gl_pathv[i]);
			auto f = fopen(type, "r");
			char text[32] = "";
			if (f && fgets(text, sizeof text, f))
				yes = !strncmp(text, "Mains", 5) && readint(g.gl_pathv[i], &online) && online;
			if (f)
				fclose(f);
		}
		globfree(&g);
	}
	return yes;
}

static void led(bool red)
{
	static int last = -1;
	if (last == red)
		return;
	int fd = open("/sys/class/leds/red:charging/brightness", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (write(fd, red ? "2" : "0", 1) == 1)
		last = red;
	close(fd);
}

static bool consolemode;

static void consolenotice(const char *text)
{
	glob_t g;
	if (glob("/dev/pts/[0-9]*", 0, nullptr, &g))
		return;
	for (size_t i = 0; i < g.gl_pathc; i++) {
		int fd = open(g.gl_pathv[i], O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		dprintf(fd, "\a\0337\033[1;1H\033[2K\033[1;33m%s\033[0m\0338", text);
		close(fd);
	}
	globfree(&g);
}

static void notice(const char *text, const char *seconds)
{
	char out[8];
	if (consolemode) {
		consolenotice(text);
		return;
	}
	char *argv[] = { "tinyhat-notice", (char *)text, (char *)seconds, nullptr };
	run(out, sizeof out, argv);
}

enum { LOW = 10, VERYLOW = 5, SLEEPY = 3, EMPTY = 2, EMPTYSECS = 60 };

static bool cansleep(void)
{
	static int can = -1;
	char out[8];
	if (can < 0) {
		char *argv[] = { "sleepmode", "--can", nullptr };
		can = run(out, sizeof out, argv) && !strncmp(out, "yes", 3);
	}
	return can;
}

static void batterysleep(int cap, bool discharging)
{
	static bool announced, stay;
	char text[128], out[16] = "";
	if (!discharging || cap > SLEEPY) {
		announced = stay = false;
		return;
	}
	if (stay || cap <= EMPTY || !cansleep())
		return;
	if (!announced) {
		announced = true;
		snprintf(text, sizeof text, "The battery is at %d%%, going to sleep soon. The power button ends it", cap);
		notice(text, "30");
		return;
	}
	char *argv[] = { "doas", "-n", "/usr/bin/sleepmode", "--battery", nullptr };
	stay = !run(out, sizeof out, argv) || strncmp(out, "timer", 5);
}

// Warn at 10% and 5%, sleep at 3% where that works, and power off when the battery has been at 2% for a minute. A battery that never reported more
// than that is broken or misread, and does not power off the machine.
static void lowbattery(int cap, bool discharging)
{
	static int warned = 101;
	static bool healthy;
	static time_t emptysince;
	struct timespec now;
	char text[96], out[8];
	if (!discharging) {
		if (warned <= LOW)
			notice("The charger is connected", "5");
		warned = 101;
		emptysince = 0;
		batterysleep(cap, false);
		led(false);
		return;
	}
	batterysleep(cap, true);
	led(cap <= VERYLOW);
	healthy |= cap > EMPTY;
	if (cap > EMPTY)
		emptysince = 0;
	if (cap <= VERYLOW && warned > VERYLOW) {
		warned = VERYLOW;
		snprintf(text, sizeof text, "The battery is almost empty (%d%%), save your work and connect a charger", cap);
		if (cap > EMPTY || !healthy)
			notice(text, "60");
	} else if (cap <= LOW && warned > LOW) {
		warned = LOW;
		snprintf(text, sizeof text, "The battery is low (%d%%), please connect a charger", cap);
		notice(text, "20");
	}
	if (cap > EMPTY || !healthy)
		return;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (!emptysince) {
		emptysince = now.tv_sec;
		notice("The battery is empty, powering off in one minute", "60");
	} else if (now.tv_sec - emptysince >= EMPTYSECS) {
		char *argv[] = { "poweroff", nullptr };
		char *bare[] = { "sh", "-c", "/usr/lib/tinyhat/persist stop; sync; exec systemctl poweroff -ff", nullptr };
		emptysince = now.tv_sec;
		if (consolemode && access("/run/systemd/system", F_OK)) {
			run(out, sizeof out, bare);
			return;
		}
		run(out, sizeof out, argv);
	}
}

// True when a temperature sensor is at 90 °C, or within 10 °C of its critical temperature
static bool hot(void)
{
	glob_t g;
	bool yes = false;
	if (glob("/sys/class/hwmon/hwmon*/temp*_input", 0, nullptr, &g))
		return false;
	for (size_t i = 0; i < g.gl_pathc && !yes; i++) {
		char crit[512];
		int t, c;
		if (!readint(g.gl_pathv[i], &t) || t <= 0 || t > 150000)
			continue;
		snprintf(crit, sizeof crit, "%.*s_crit", (int)(strlen(g.gl_pathv[i]) - strlen("_input")), g.gl_pathv[i]);
		yes = t >= 90000 || (readint(crit, &c) && c > 20000 && c <= 150000 && t >= c - 10000);
	}
	globfree(&g);
	return yes;
}

static bool hasfans(void)
{
	glob_t g;
	bool yes = false;
	if (glob("/sys/class/hwmon/hwmon*/pwm[0-9]", 0, nullptr, &g))
		return false;
	for (size_t i = 0; i < g.gl_pathc && !yes; i++) {
		char path[520];
		snprintf(path, sizeof path, "%.511s_enable", g.gl_pathv[i]);
		yes = !access(g.gl_pathv[i], W_OK) && !access(path, W_OK);
	}
	globfree(&g);
	return yes;
}

static bool hciup(int id)
{
	unsigned char info[128] = { 0 };
	int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, 1);
	if (fd < 0)
		return false;
	info[0] = id & 0xff;
	info[1] = (id >> 8) & 0xff;
	bool up = ioctl(fd, _IOR('H', 211, int), info) == 0 && (info[16] & 1);
	close(fd);
	return up;
}

static int bluetooth(void)
{
	auto d = opendir("/sys/class/bluetooth");
	struct dirent *e;
	int adapters = 0, up = 0, links = 0;
	if (!d)
		return -1;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "hci", 3))
			continue;
		if (strchr(e->d_name, ':'))
			links++;
		else {
			adapters++;
			up |= hciup(atoi(e->d_name + 3));
		}
	}
	closedir(d);
	return adapters ? up ? 1 + links : 0 : -1;
}

static void popup(char *const argv[])
{
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t attr;
	sigset_t none;
	pid_t pid;
	sigemptyset(&none);
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawnattr_init(&attr);
	posix_spawnattr_setsigmask(&attr, &none);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
	if (!posix_spawnp(&pid, argv[0], &fa, &attr, argv, environ))
		while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
			;
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&attr);
}

static bool guard(char *text, size_t size)
{
	static time_t seen;
	char newest[128] = "", who[64] = "", info[64] = "";
	bool newssh = false;
	int ssh = 0, scans = 0;
	time_t latest = 0, now = time(nullptr);
	auto d = opendir("/run/tinyhat-guard");
	struct dirent *e;
	if (!seen)
		seen = now;
	if (!d)
		return false;
	while ((e = readdir(d))) {
		struct stat st;
		bool isssh = !strncmp(e->d_name, "ssh-", 4);
		if ((!isssh && strncmp(e->d_name, "scan-", 5)) || fstatat(dirfd(d), e->d_name, &st, 0) || st.st_mtime <= now)
			continue;
		*(isssh ? &ssh : &scans) += 1;
		if (st.st_ctime >= latest) {
			latest = st.st_ctime;
			newssh = isssh;
			snprintf(who, sizeof who, "%.48s", strchr(e->d_name, '-') + 1);
			if (isssh) {
				struct tm tm;
				localtime_r(&st.st_mtime, &tm);
				strftime(info, sizeof info, "Blocked until %H:%M", &tm);
			} else
				snprintf(info, sizeof info, "The firewall keeps the ports closed");
			snprintf(newest, sizeof newest, isssh ? "%.48s is guessing SSH passwords" : "%.48s is scanning the ports", strchr(e->d_name, '-') + 1);
		}
	}
	closedir(d);
	if (!latest)
		return false;
	if (ssh + scans == 1)
		snprintf(text, size, "A %s", newest);
	else if (ssh && scans)
		snprintf(text, size, "A %d guessing SSH passwords, %d scanning the ports", ssh, scans);
	else
		snprintf(text, size, "A %d addresses are %s", ssh + scans, ssh ? "guessing SSH passwords" : "scanning the ports");
	if (latest > seen) {
		seen = latest + 60;
		char *argv[] = { "setsid", "-f", "tinyhat-achievement", "-w", "-t", "8", "-c",
			newssh ? "Guessing SSH passwords" : "Scanning the ports", who, info, nullptr };
		popup(argv);
	}
	return true;
}

static void add(char *line, size_t size, const char *item)
{
	size_t len = strlen(line);
	snprintf(line + len, size - len, "%s%s", len ? "\t" : "", item);
}

static void status(char *line, size_t size, const char *rundir, bool cachedvolume, bool silent)
{
	char item[512], text[256], path[512];
	char addr[64] = "";
	*line = '\0';
	snprintf(path, sizeof path, "%s/tinyhat-share.pid", rundir);
	bool share = !access(path, F_OK), ssh = running("dropbear");
	snprintf(path, sizeof path, "%s/tinyhat-share-gemini.pid", rundir);
	bool gemini = !access(path, F_OK);
	if (share || gemini || ssh) {
		char *argv[] = { "tinyhat-addr", nullptr };
		run(addr, sizeof addr, argv);
		trim(addr);
	}
	if (share || gemini) {
		const char *a = *addr ? addr : "this-computer";
		snprintf(item, sizeof item, "S %s%s%s%s%s", share ? "http://" : "", share ? a : "",
			share && gemini ? " and " : "", gemini ? "gemini://" : "", gemini ? a : "");
		add(line, size, item);
	}
	if (ssh) {
		bool atboot = !access("/var/lib/tinyhat/ssh-at-boot", F_OK)
			|| !access("/etc/systemd/system/multi-user.target.wants/dropbear.service", F_OK);
		snprintf(item, sizeof item, "K %d %s", (*addr && online(nullptr, 0)) + 2 * atboot, *addr ? addr : "localhost");
		add(line, size, item);
	}
	if (guard(item, sizeof item))
		add(line, size, item);
	char ip[64], dev[64], wired[64], wiredip[64];
	bool up = online(dev, sizeof dev), wireless = up && netattr(dev, "wireless"), cabled = cable(wired, sizeof wired);
	*text = '\0';
	if (cabled ? radio() : !up || wireless || !netattr(dev, "device"))
		wifi(text, sizeof text, ip, sizeof ip);
	if (*text && cabled) {
		address(wired, wiredip, sizeof wiredip);
		snprintf(item, sizeof item, "W 4 %s %s %s", wiredip, *ip ? ip : "-", text);
	} else if (*text) {
		snprintf(item, sizeof item, "W %d %s %s", up && !silent ? 2 : 1, *ip ? ip : "-", text);
	} else if (up) {
		if (cabled) {
			snprintf(dev, sizeof dev, "%s", wired);
			wireless = false;
		}
		address(dev, ip, sizeof ip);
		snprintf(item, sizeof item, "W %d %s %s", !wireless ? 3 : silent ? 1 : 2, ip, dev);
	} else {
		snprintf(item, sizeof item, "W 0");
	}
	add(line, size, item);
	char names[MAXBAT][BATNAME];
	auto nbat = batteries(names);
	if (nbat > 0) {
		auto plugged = charging();
		int most = -1;
		bool discharging = false;
		for (int i = 0; i < nbat; i++) {
			char path[600];
			int cap;
			discharging |= supplyattr(names[i], "status", text, sizeof text) && !strcmp(text, "Discharging");
			snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", names[i]);
			if (readint(path, &cap)) {
				snprintf(item, sizeof item, "%c %d%%", plugged ? 'C' : 'B', cap);
				add(line, size, item);
				if (cap > most)
					most = cap;
			}
		}
		if (most >= 0)
			lowbattery(most, discharging && !plugged);
	}
	if (running("tinyhat-fand") && hasfans()) {
		auto f = fopen("/var/lib/tinyhat-fan/mode", "r");
		*text = '\0';
		if (f) {
			if (fgets(text, sizeof text, f))
				text[strcspn(text, "\n")] = '\0';
			fclose(f);
		}
		if (!strcmp(text, "full") || !strcmp(text, "medium") || !strcmp(text, "chill")) {
			snprintf(item, sizeof item, "F %s", text);
			add(line, size, item);
		}
	}
	if (hot())
		add(line, size, "H");
	int bt = bluetooth();
	if (bt >= 0) {
		snprintf(item, sizeof item, "T %d", bt);
		add(line, size, item);
	}
	volume(text, sizeof text, cachedvolume);
	if (*text)
		add(line, size, text);
	auto now = time(nullptr);
	struct tm tm;
	tzset();
	size_t len = strftime(text, sizeof text - 4, clockformats[clockmode()], localtime_r(&now, &tm));
	if (len && text[len - 1] == '@')
		strcpy(text + len - 1, tm.tm_hour < 12 ? " am" : " pm");
	add(line, size, text);
}

// Signal the running tinyhat-status: SIGUSR1 to update everything, SIGUSR2 to update with the cached volume
static int refresh(int sig)
{
	char cmdline[256] = "";
	auto f = fopen(pidfile, "r");
	int pid = 0;
	if (!f)
		return 1;
	if (fscanf(f, "%d", &pid) != 1)
		pid = 0;
	fclose(f);
	char path[64];
	snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
	f = pid > 0 ? fopen(path, "r") : nullptr;
	if (!f)
		return 1;
	size_t n = fread(cmdline, 1, sizeof cmdline - 1, f);
	fclose(f);
	cmdline[n] = '\0';
	return strstr(cmdline, "tinyhat-status") && !kill(pid, sig) ? 0 : 1;
}

static void ntpsync(const char *rundir)
{
	char stamp[512];
	struct stat st;
	auto now = time(nullptr);
	snprintf(stamp, sizeof stamp, "%s/tinyhat-ntp.stamp", rundir);
	if (!stat(stamp, &st) && st.st_mtime <= now && now - st.st_mtime < 10)
		return;
	if (!online(nullptr, 0))
		return;
	auto f = fopen(stamp, "w");
	if (f)
		fclose(f);
	char *args[] = { "doas", "-n", "systemctl", "start", "--no-block", "tinyhat-timesync-now.service", nullptr };
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	pid_t pid;
	posix_spawnp(&pid, args[0], &fa, nullptr, args, environ);
	posix_spawn_file_actions_destroy(&fa);
}

static int batterywatch(void)
{
	int lock = open("/sys/class/power_supply", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return 0;
	consolemode = true;
	for (;; sleep(INTERVAL)) {
		char names[MAXBAT][BATNAME], text[32], path[600];
		int most = -1, cap;
		bool discharging = false;
		auto n = batteries(names);
		for (int i = 0; i < n; i++) {
			discharging |= supplyattr(names[i], "status", text, sizeof text) && !strcmp(text, "Discharging");
			snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", names[i]);
			if (readint(path, &cap) && cap > most)
				most = cap;
		}
		if (most >= 0)
			lowbattery(most, discharging && !charging());
	}
}

int main(int argc, char *argv[])
{
	if (argc > 1 && !strcmp(argv[1], "--battery"))
		return batterywatch();
	auto rundir = getenv("XDG_RUNTIME_DIR");
	if (!rundir || !*rundir)
		rundir = "/tmp";
	snprintf(pidfile, sizeof pidfile, "%s/tinyhat-status.pid", rundir);
	if (argc > 1 && !strcmp(argv[1], "--refresh"))
		return refresh(SIGUSR1);
	if (argc > 1 && !strcmp(argv[1], "--volume"))
		return refresh(SIGUSR2);
	if (argc > 1 && !strcmp(argv[1], "--clock")) {
		nextclockmode();
		ntpsync(rundir);
		return refresh(SIGUSR2);
	}

	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	sigaddset(&set, SIGUSR2);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGHUP);
	sigprocmask(SIG_BLOCK, &set, nullptr);

	auto f = fopen(pidfile, "w");
	if (f) {
		fprintf(f, "%d\n", (int)getpid());
		fclose(f);
	}
	if (!access("/run/tinyhat/toram", F_OK) && !mounted("/persist"))
		puts("live 1");

	int sigfd = signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
	int netfd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
	struct sockaddr_nl nl = { .nl_family = AF_NETLINK, .nl_groups = RTMGRP_LINK | RTMGRP_NEIGH | RTMGRP_IPV4_IFADDR | RTMGRP_IPV4_ROUTE };
	if (netfd >= 0 && bind(netfd, (struct sockaddr *)&nl, sizeof nl)) {
		close(netfd);
		netfd = -1;
	}

	bool cachedvolume = false, silent = false;
	in_addr_t router = 0;
	for (;;) {
		char line[2048];
		auto current = gateway();
		if (current != router) {
			router = current;
			silent = false;
		}
		status(line, sizeof line, rundir, cachedvolume, silent);
		if (printf("%s\n", line) < 0 || fflush(stdout))
			break;
		nudge(router);
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		long long start = now.tv_sec * 1000000000LL + now.tv_nsec;
		long long end = MIN(start + (silent ? SILENTINTERVAL : INTERVAL) * 1000000000LL, (now.tv_sec / 60 + 1) * 60000000000LL);
		struct pollfd fds[] = { { .fd = sigfd, .events = POLLIN }, { .fd = netfd, .events = POLLIN } };
		struct signalfd_siginfo si = {};
		bool changed = false;
		int ready;
		do {
			clock_gettime(CLOCK_REALTIME, &now);
			long long left = end - (now.tv_sec * 1000000000LL + now.tv_nsec);
			left = left < 0 ? 0 : MIN(left, INTERVAL * 1000000000LL);
			ready = ppoll(fds, 2, &(struct timespec){ .tv_sec = left / 1000000000, .tv_nsec = left % 1000000000 }, nullptr);
			changed = ready > 0 && fds[1].revents && netchanged(netfd, router, &silent);
		} while (ready > 0 && !fds[0].revents && !changed);
		if (ready > 0 && fds[0].revents && read(sigfd, &si, sizeof si) == sizeof si
				&& (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT || si.ssi_signo == SIGHUP))
			break;
		cachedvolume = si.ssi_signo == SIGUSR2;
		if (changed) {
			// A connection changes in several steps, so wait a little for the rest of them
			nanosleep(&(struct timespec){ .tv_nsec = 400000000 }, nullptr);
			netchanged(netfd, router, &silent);
			cachedvolume = si.ssi_signo != SIGUSR1;
		}
	}
	unlink(pidfile);
	return 0;
}
