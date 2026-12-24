#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { INTERVAL = 37 };

extern char **environ;

static char pidfile[512];

static const char *clockformats[] = { "%Y-%m-%d %H:%M", "%H:%M", "%Y-%m-%d" };

static void clockpath(char *path, size_t size)
{
	auto state = getenv("XDG_STATE_HOME");
	if (state && *state)
		snprintf(path, size, "%s/tinyhat/clock", state);
	else
		snprintf(path, size, "%s/.local/state/tinyhat/clock", getenv("HOME") ? getenv("HOME") : "/tmp");
}

static int clockmode(void)
{
	char path[600];
	int mode = 0;
	clockpath(path, sizeof path);
	auto f = fopen(path, "r");
	if (f) {
		if (fscanf(f, "%d", &mode) != 1)
			mode = 0;
		fclose(f);
	}
	return mode >= 0 && mode < (int)(sizeof clockformats / sizeof *clockformats) ? mode : 0;
}

static void nextclockmode(void)
{
	char path[600];
	int mode = (clockmode() + 1) % (int)(sizeof clockformats / sizeof *clockformats);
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

static bool online(void)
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
			found = !strncmp(line, "00000000000000000000000000000000 00 ", 36) && !strstr(line, " lo\n");
		fclose(f);
	}
	return found;
}

static bool wifi_hardware(void)
{
	glob_t g;
	if (glob("/sys/class/ieee80211/*", 0, nullptr, &g))
		return false;
	globfree(&g);
	return true;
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
	char out[8];
	if (last == red || access("/sys/class/leds/red:charging/brightness", F_OK))
		return;
	last = red;
	char *argv[] = { "doas", "-n", "sh", "-c", red ? "echo 1 > /sys/class/leds/red:charging/brightness"
			: "echo 0 > /sys/class/leds/red:charging/brightness", nullptr };
	run(out, sizeof out, argv);
}

static void notice(const char *text, const char *seconds)
{
	char out[8];
	char *argv[] = { "tinyhat-notice", (char *)text, (char *)seconds, nullptr };
	run(out, sizeof out, argv);
}

enum { LOW = 10, VERYLOW = 5, EMPTY = 2, EMPTYSECS = 60 };

// Warn at 10% and 5%, and power off when the battery has been at 2% for a minute. A battery that never reported more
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
		led(false);
		return;
	}
	led(cap <= LOW);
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
		emptysince = now.tv_sec;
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

static void add(char *line, size_t size, const char *item)
{
	size_t len = strlen(line);
	snprintf(line + len, size - len, "%s%s", len ? "\t" : "", item);
}

static void status(char *line, size_t size, const char *rundir, bool cachedvolume)
{
	char item[512], text[256], path[512];
	char addr[64] = "";
	*line = '\0';
	snprintf(path, sizeof path, "%s/tinyhat-share.pid", rundir);
	bool share = !access(path, F_OK), ssh = running("dropbear");
	if (share || ssh) {
		char *argv[] = { "tinyhat-addr", nullptr };
		run(addr, sizeof addr, argv);
		trim(addr);
	}
	if (share) {
		snprintf(item, sizeof item, "S http://%s", *addr ? addr : "this-computer");
		add(line, size, item);
	}
	if (ssh) {
		snprintf(item, sizeof item, "K %d %s", *addr && online(), *addr ? addr : "localhost");
		add(line, size, item);
	}
	char ip[64];
	wifi(text, sizeof text, ip, sizeof ip);
	if (*text) {
		snprintf(item, sizeof item, "W %d %s %s", online() ? 2 : 1, *ip ? ip : "-", text);
		add(line, size, item);
	} else if (wifi_hardware() && !online()) {
		add(line, size, "W");
	}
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
	strftime(text, sizeof text, clockformats[clockmode()], localtime_r(&now, &tm));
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
	if (!online())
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

int main(int argc, char *argv[])
{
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

	bool cachedvolume = false;
	for (;;) {
		char line[2048];
		status(line, sizeof line, rundir, cachedvolume);
		if (printf("%s\n", line) < 0 || fflush(stdout))
			break;
		struct timespec now, wait = { .tv_sec = INTERVAL };
		clock_gettime(CLOCK_REALTIME, &now);
		long long left = (60 - now.tv_sec % 60) * 1000000000LL - now.tv_nsec;
		if (left < INTERVAL * 1000000000LL) {
			wait.tv_sec = left / 1000000000;
			wait.tv_nsec = left % 1000000000;
		}
		int sig = sigtimedwait(&set, nullptr, &wait);
		if (sig == SIGTERM || sig == SIGINT || sig == SIGHUP)
			break;
		cachedvolume = sig == SIGUSR2;
	}
	unlink(pidfile);
	return 0;
}
