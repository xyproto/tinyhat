// tinyhat-mountroot is the /init of Tiny Hat's initramfs. It finds the boot medium (an XFS partition labeled TINYHAT,
// a CD with tinyhat/root.sfs on it, or the .iso file of one on another partition, like on a Ventoy stick), mounts the squashfs root file system (copied to RAM when there is room),
// sets up persistence (a THDATA partition on the boot disk, or a save file on another disk) under an overlay, and
// switches to the real root and its init. When something fails, it shows the guru meditation screen
// (tinyhat-guru). Run as /run/initramfs/shutdown, it is the shutdown helper that systemd runs at power off.
//
// Kernel command line: tinyhat.label=LABEL (TINYHAT), init=PATH (/usr/lib/systemd/systemd),
// tinyhat.toram[=0|1] (by default when there is room and no hypervisor), tinyhat.nopersist, tinyhat.reset,
// tinyhat.persist=stick|machine, quiet, tinyhat.nosplash.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <linux/reboot.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#ifndef FICLONE
#define FICLONE _IOW(0x94, 9, int)
#endif

#define SYSTEMD "/usr/lib/systemd/systemd"
#define SPLASH_FIFO "/run/tinyhat-splash"
#define TINYHAT_DISK 0x7417a700u
#define MIB (1LL << 20)

extern char **environ;

static int quiet, splash = 1;
static char dev[PATH_MAX], medium[PATH_MAX], disk[NAME_MAX + 1];
static const char *where = "";

static void guru(const char *what, int retry);
static long long mem_total(void);

static int exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

static int is_block(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISBLK(st.st_mode);
}

static int is_fifo(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISFIFO(st.st_mode);
}

static void msleep(long ms)
{
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
	while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
		;
}

static char *read_string(const char *path)
{
	FILE *f = fopen(path, "re");
	if (!f)
		return strdup("");
	char *buf = NULL;
	size_t len = 0, cap = 0, n;
	char chunk[4096];
	while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
		if (len + n + 1 > cap) {
			cap = (len + n + 1) * 2;
			buf = realloc(buf, cap);
		}
		memcpy(buf + len, chunk, n);
		len += n;
	}
	fclose(f);
	if (!buf)
		return strdup("");
	buf[len] = 0;
	return buf;
}

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
		s[--n] = 0;
	size_t i = strspn(s, " \t\n\r");
	if (i)
		memmove(s, s + i, n - i + 1);
}

static char *read_trimmed(const char *path)
{
	char *s = read_string(path);
	trim(s);
	return s;
}

static void write_file(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return;
	ssize_t unused = write(fd, s, strlen(s));
	(void)unused;
	close(fd);
}

static void mkdir_all(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
}

static void resolve(const char *path, char *out, size_t n)
{
	char buf[PATH_MAX];
	if (realpath(path, buf))
		snprintf(out, n, "%s", buf);
	else
		snprintf(out, n, "%s", path);
}

static const char *base_name(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

static int starts(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

static uint32_t le32(const unsigned char *b)
{
	return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

// tell writes a line on the console, unless the boot is quiet
static void tell(const char *s)
{
	if (!quiet) {
		printf("%s\n", s);
		fflush(stdout);
	}
}

// say sends a command to the boot splash (msg TEXT, progress N, hat DIR FILE, quit), if it runs, waiting at most a
// second for it
static void say(const char *fmt, ...)
{
	if (!is_fifo(SPLASH_FIFO))
		return;
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	for (int i = 0; i < 50; i++) {
		int fd = open(SPLASH_FIFO, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0 && errno == ENXIO) {
			msleep(20);
			continue;
		}
		if (fd >= 0) {
			ssize_t unused = write(fd, line, strlen(line));
			(void)unused;
			close(fd);
		}
		return;
	}
}

// do_mount mounts with mount(8)-style options: the flags among them, and the rest as file system data
static int do_mount(const char *src, const char *target, const char *fstype, const char *opts)
{
	unsigned long flags = 0;
	char data[512] = "", buf[512];
	snprintf(buf, sizeof buf, "%s", opts);
	for (char *save = NULL, *o = strtok_r(buf, ",", &save); o; o = strtok_r(NULL, ",", &save)) {
		if (!strcmp(o, "ro"))
			flags |= MS_RDONLY;
		else if (!strcmp(o, "noatime"))
			flags |= MS_NOATIME;
		else if (!strcmp(o, "lazytime"))
			flags |= 1UL << 25;
		else if (!strcmp(o, "nosuid"))
			flags |= MS_NOSUID;
		else if (!strcmp(o, "nodev"))
			flags |= MS_NODEV;
		else if (!strcmp(o, "noexec"))
			flags |= MS_NOEXEC;
		else {
			if (*data)
				strncat(data, ",", sizeof data - strlen(data) - 1);
			strncat(data, o, sizeof data - strlen(data) - 1);
		}
	}
	return mount(src, target, fstype, flags, *data ? data : NULL);
}

static void check(int rc, const char *what)
{
	if (rc != 0) {
		char msg[1024];
		snprintf(msg, sizeof msg, "%s: %s", what, strerror(errno));
		guru(msg, 0);
	}
}

static char *mount_field(const char *target, int n)
{
	char *all = read_string("/proc/mounts"), *found = NULL;
	for (char *save = NULL, *line = strtok_r(all, "\n", &save); line && !found; line = strtok_r(NULL, "\n", &save)) {
		char *f[4] = { 0 }, *s2 = NULL;
		int i = 0;
		for (char *t = strtok_r(line, " ", &s2); t && i < 4; t = strtok_r(NULL, " ", &s2))
			f[i++] = t;
		if (i > n && f[1] && !strcmp(f[1], target))
			found = strdup(f[n]);
	}
	free(all);
	return found;
}

static int mounted(const char *target)
{
	char *f = mount_field(target, 1);
	free(f);
	return f != NULL;
}

static long long mem_total(void)
{
	char *s = read_string("/proc/meminfo"), *p = strstr(s, "MemTotal:");
	long long kb = p ? atoll(p + 9) : 0;
	free(s);
	return kb * 1024;
}

// loop_setup attaches a file to a free loop device, and returns the loop device, open
static int loop_setup(const char *file, int ro, int keep, char *name, size_t n)
{
	int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
	if (ctl < 0)
		return -1;
	int num = ioctl(ctl, LOOP_CTL_GET_FREE);
	close(ctl);
	if (num < 0)
		return -1;
	snprintf(name, n, "/dev/loop%d", num);
	int flag = (ro ? O_RDONLY : O_RDWR) | O_CLOEXEC;
	int f = open(file, flag);
	if (f < 0)
		return -1;
	int l = -1;
	for (int i = 0; i < 50 && (l = open(name, flag)) < 0; i++)
		msleep(20);
	if (l < 0) {
		close(f);
		return -1;
	}
	int low = ro && mem_total() < 128 << 20;
	struct loop_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.fd = f;
	cfg.info.lo_flags = (keep ? 0 : LO_FLAGS_AUTOCLEAR) | (ro ? LO_FLAGS_READ_ONLY : 0) | (low ? LO_FLAGS_DIRECT_IO : 0);
	snprintf((char *)cfg.info.lo_file_name, sizeof cfg.info.lo_file_name, "%s", file);
	int rc = ioctl(l, LOOP_CONFIGURE, &cfg);
	int e = errno;
	close(f);
	if (rc < 0) {
		close(l);
		errno = e;
		return -1;
	}
	if (low)
		ioctl(l, BLKRASET, 64UL);
	return l;
}

// mount_loop mounts a file through a free loop device, read-only when opts start with "ro". The loop device goes away
// when it is unmounted (LO_FLAGS_AUTOCLEAR), so it is kept open until the mount holds it: closing it first would
// detach it, and the mount would read from a loop device that is being taken down (EIO)
static int mount_loop(const char *file, const char *dir, const char *fstype, const char *opts)
{
	int ro = !strcmp(opts, "ro") || starts(opts, "ro,");
	char name[64];
	int l = loop_setup(file, ro, 0, name, sizeof name);
	if (l < 0)
		return -1;
	int rc = do_mount(name, dir, fstype, opts);
	int e = errno;
	close(l);
	errno = e;
	return rc;
}

static int read_at(const char *path, off_t off, void *b, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t r = pread(fd, b, n, off);
	close(fd);
	return r == (ssize_t)n;
}

// fs_label is the label of an XFS or ext4 file system, or ""
static void fs_label(const char *path, char *out)
{
	unsigned char b[1160];
	out[0] = 0;
	if (!read_at(path, 0, b, sizeof b))
		return;
	if (!memcmp(b, "XFSB", 4)) {
		memcpy(out, b + 108, 12);
		out[12] = 0;
	} else if ((b[0x438] | b[0x439] << 8) == 0xef53) {
		memcpy(out, b + 0x478, 16);
		out[16] = 0;
	}
}

static void fs_uuid(const char *path, char *out)
{
	unsigned char b[48];
	out[0] = 0;
	if (!read_at(path, 0, b, sizeof b) || memcmp(b, "XFSB", 4))
		return;
	for (int i = 0; i < 16; i++)
		out += sprintf(out, i == 4 || i == 6 || i == 8 || i == 10 ? "-%02x" : "%02x", b[32 + i]);
}

// fs_type tells the file system on a device from its superblock: ext4 (ext2, ext3 and ext4), xfs, vfat, exfat, ntfs
static const char *fs_type(const char *path)
{
	unsigned char b[2048];
	if (!read_at(path, 0, b, sizeof b))
		return "";
	if (!memcmp(b, "XFSB", 4))
		return "xfs";
	if ((b[0x438] | b[0x439] << 8) == 0xef53)
		return "ext4";
	if (!memcmp(b + 3, "NTFS    ", 8))
		return "ntfs";
	if (!memcmp(b + 3, "EXFAT   ", 8))
		return "exfat";
	if (!memcmp(b + 0x36, "FAT", 3) || !memcmp(b + 0x52, "FAT32", 5))
		return "vfat";
	return "";
}

static int by_name(const struct dirent **a, const struct dirent **b)
{
	return strcmp((*a)->d_name, (*b)->d_name);
}

static int visible(const struct dirent *e)
{
	return strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
}

static int list_dir(const char *dir, struct dirent ***out)
{
	int n = scandir(dir, out, visible, by_name);
	if (n < 0)
		*out = NULL;
	return n < 0 ? 0 : n;
}

static void free_list(struct dirent **list, int n)
{
	for (int i = 0; i < n; i++)
		free(list[i]);
	free(list);
}

static int is_partition(const char *d, const char *name)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "/sys/block/%s/%s/partition", d, name);
	return starts(name, d) && exists(p);
}

static void find_label(const char *label, const char *uuid, const char *only, char *out, size_t n)
{
	struct dirent **list;
	char d[PATH_MAX], l[24], u[40];
	snprintf(d, sizeof d, only ? "/sys/block/%s" : "/sys/class/block", only);
	int count = list_dir(d, &list);
	out[0] = 0;
	for (int i = 0; i < count && !out[0]; i++) {
		if (only && !is_partition(only, list[i]->d_name))
			continue;
		snprintf(d, sizeof d, "/dev/%s", list[i]->d_name);
		if (!is_block(d))
			continue;
		fs_label(d, l);
		if (strcmp(l, label))
			continue;
		if (uuid && uuid[0]) {
			fs_uuid(d, u);
			if (strcasecmp(u, uuid))
				continue;
		}
		snprintf(out, n, "%s", d);
	}
	free_list(list, count);
}

static int skipped_disk(const char *n, int cd_too)
{
	return starts(n, "loop") || starts(n, "ram") || starts(n, "zram") || starts(n, "fd") || (cd_too && starts(n, "sr"));
}

static int iso_matches(const char *path, const char *uuid)
{
	char b[2048], u[40];
	if (!read_at(path, 32768, b, sizeof b) || memcmp(b + 1, "CD001", 5))
		return 0;
	const char *t = b + 830;
	snprintf(u, sizeof u, "%.4s-%.2s-%.2s-%.2s-%.2s-%.2s-%.2s", t, t + 4, t + 6, t + 8, t + 10, t + 12, t + 14);
	return !uuid || !uuid[0] || !strcmp(u, uuid);
}

static int try_cd(const char *n, const char *uuid, char *out, size_t size)
{
	char d[PATH_MAX];
	if (skipped_disk(n, 0))
		return 0;
	snprintf(d, sizeof d, "/dev/%s", n);
	if (!is_block(d) || !iso_matches(d, uuid))
		return 0;
	mkdir_all("/run/tinyhat/boot");
	if (do_mount(d, "/run/tinyhat/boot", "iso9660", "ro") != 0)
		return 0;
	if (exists("/run/tinyhat/boot/tinyhat/root.sfs")) {
		snprintf(out, size, "%s", d);
		return 1;
	}
	umount("/run/tinyhat/boot");
	return 0;
}

// find_cd finds a CD (an ISO 9660 file system) with tinyhat/root.sfs on it, and leaves it mounted at /run/tinyhat/boot
static void find_cd(const char *uuid, char *out, size_t n)
{
	struct dirent **list;
	int count = list_dir("/sys/block", &list);
	out[0] = 0;
	for (int pass = 0; pass < 2 && !out[0]; pass++)
		for (int i = 0; i < count && !out[0]; i++)
			if (starts(list[i]->d_name, "sr") == !pass)
				try_cd(list[i]->d_name, uuid, out, n);
	free_list(list, count);
}

static int removable(const char *d)
{
	char p[PATH_MAX], r[PATH_MAX];
	snprintf(p, sizeof p, "/sys/block/%s/removable", d);
	char *s = read_trimmed(p);
	int yes = !strcmp(s, "1");
	free(s);
	snprintf(p, sizeof p, "/sys/block/%s/device", d);
	resolve(p, r, sizeof r);
	yes = yes || strstr(r, "/usb") != NULL;
	snprintf(p, sizeof p, "/sys/block/%s/device/type", d);
	s = read_trimmed(p);
	yes = yes || !strcmp(s, "SD");
	free(s);
	return yes;
}

// is_tinyhat_disk tells if the disk has the MBR disk id of a Tiny Hat image
static int try_iso(const char *dir, int depth, const char *uuid, char *out, size_t n)
{
	struct dirent **list;
	int count = list_dir(dir, &list), found = 0;
	for (int pass = 0; pass < 2 && !found; pass++)
		for (int i = 0; i < count && !found; i++) {
			const char *name = list[i]->d_name, *dot = strrchr(name, '.');
			char p[PATH_MAX], loop[64];
			struct stat st;
			if (name[0] == '.' || name[0] == '$' || snprintf(p, sizeof p, "%s/%s", dir, name) >= (int)sizeof p ||
			    lstat(p, &st) != 0)
				continue;
			if (pass && depth > 0 && S_ISDIR(st.st_mode))
				found = try_iso(p, depth - 1, uuid, out, n);
			if (pass || !S_ISREG(st.st_mode) || !dot || strcasecmp(dot, ".iso") || !iso_matches(p, uuid))
				continue;
			int l = loop_setup(p, 1, 1, loop, sizeof loop);
			if (l < 0)
				continue;
			mkdir_all("/run/tinyhat/boot");
			if (do_mount(loop, "/run/tinyhat/boot", "iso9660", "ro") == 0) {
				found = exists("/run/tinyhat/boot/tinyhat/root.sfs");
				if (!found)
					umount("/run/tinyhat/boot");
			}
			if (found)
				snprintf(out, n, "%s", loop);
			else
				ioctl(l, LOOP_CLR_FD, 0);
			close(l);
		}
	free_list(list, count);
	return found;
}

static int try_iso_partition(const char *name, int depth, const char *uuid, char *out, size_t n)
{
	static const char host[] = "/run/tinyhat/isohost";
	static const char *const types[][3] = {
		{ "exfat", "exfat", "ro" },
		{ "vfat", "vfat", "ro,iocharset=iso8859-1,utf8" },
		{ "ntfs", "ntfs3", "ro" },
		{ "ext4", "ext4", "ro,noload" },
		{ "xfs", "xfs", "ro,norecovery" },
	};
	char d[PATH_MAX];
	snprintf(d, sizeof d, "/dev/%s", name);
	const char *type = is_block(d) ? fs_type(d) : "";
	for (size_t i = 0; i < sizeof types / sizeof *types; i++) {
		if (strcmp(type, types[i][0]))
			continue;
		mkdir_all(host);
		if (do_mount(d, host, types[i][1], types[i][2]) != 0)
			return 0;
		if (try_iso(host, depth, uuid, out, n)) {
			snprintf(medium, sizeof medium, "%s", d);
			return 1;
		}
		umount2(host, MNT_DETACH);
	}
	return 0;
}

static void find_iso(const char *uuid, int all, int restart, char *out, size_t n)
{
	static char seen[128][32];
	static int nseen;
	struct dirent **list;
	int count = list_dir("/sys/class/block", &list);
	if (restart)
		nseen = 0;
	out[0] = 0;
	for (int i = 0; i < count && !out[0] && nseen < 128; i++) {
		const char *name = list[i]->d_name;
		char p[PATH_MAX], r[PATH_MAX];
		int known = skipped_disk(name, 1);
		for (int j = 0; j < nseen && !known; j++)
			known = !strcmp(seen[j], name);
		if (known || strlen(name) >= sizeof seen[0])
			continue;
		snprintf(p, sizeof p, "/sys/class/block/%s/partition", name);
		int part = exists(p);
		snprintf(p, sizeof p, part ? "/sys/class/block/%s/.." : "/sys/class/block/%s", name);
		resolve(p, r, sizeof r);
		int stick = removable(base_name(r));
		if (!stick && !all)
			continue;
		strcpy(seen[nseen++], name);
		try_iso_partition(name, stick ? 5 : 3, uuid, out, n);
	}
	free_list(list, count);
}

static int is_tinyhat_disk(const char *d)
{
	char p[PATH_MAX];
	unsigned char b[4];
	snprintf(p, sizeof p, "/dev/%s", d);
	return read_at(p, 440, b, 4) && le32(b) == TINYHAT_DISK;
}

// part_type is the MBR partition type of partition n (1 to 4) of a disk
static int part_type(int n)
{
	char p[PATH_MAX];
	unsigned char b[16];
	snprintf(p, sizeof p, "/dev/%s", disk);
	if (!read_at(p, 446 + 16 * (n - 1), b, 16) || b[4] == 0)
		return -1;
	return b[4];
}

static int partition_count(void)
{
	struct dirent **list;
	char d[PATH_MAX];
	snprintf(d, sizeof d, "/sys/block/%s", disk);
	int count = list_dir(d, &list), parts = 0;
	for (int i = 0; i < count; i++)
		parts += is_partition(disk, list[i]->d_name);
	free_list(list, count);
	return parts;
}

static void part_num(int n, char *out, size_t size)
{
	struct dirent **list;
	char d[PATH_MAX];
	snprintf(d, sizeof d, "/sys/block/%s", disk);
	int count = list_dir(d, &list);
	out[0] = 0;
	for (int i = 0; i < count && !out[0]; i++) {
		if (!is_partition(disk, list[i]->d_name))
			continue;
		snprintf(d, sizeof d, "/sys/class/block/%s/partition", list[i]->d_name);
		char *s = read_trimmed(d);
		if (atoi(s) == n)
			snprintf(out, size, "/dev/%s", list[i]->d_name);
		free(s);
	}
	free_list(list, count);
}

static int run_cmd(char *const argv[], char *const envp[], const char *input, char *output, size_t outsize, int both)
{
	int in[2] = { -1, -1 }, out[2] = { -1, -1 };
	if ((input && pipe2(in, O_CLOEXEC) < 0) || (output && pipe2(out, O_CLOEXEC) < 0))
		return -1;
	pid_t pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		if (input)
			dup2(in[0], 0);
		if (output) {
			dup2(out[1], 1);
			if (both)
				dup2(out[1], 2);
		}
		execve(argv[0], argv, envp ? envp : environ);
		_exit(127);
	}
	if (input) {
		close(in[0]);
		ssize_t unused = write(in[1], input, strlen(input));
		(void)unused;
		close(in[1]);
	}
	if (output) {
		close(out[1]);
		size_t len = 0;
		ssize_t r;
		while (len + 1 < outsize && (r = read(out[0], output + len, outsize - 1 - len)) > 0)
			len += r;
		output[len] = 0;
		char sink[4096];
		while (read(out[0], sink, sizeof sink) > 0)
			;
		close(out[0]);
	}
	int status;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static long long grow_dos(const char *d, long long start)
{
	unsigned char mbr[16], bs[512];
	if (!read_at(d, 446, mbr, 16) || mbr[4] != 0x0e)
		return start;
	long long pstart = le32(mbr + 8), psize = le32(mbr + 12), grown = psize + 32 * 2048;
	if (pstart + psize != start || !read_at(d, pstart * 512, bs, 512) || memcmp(bs + 54, "FAT16", 5))
		return start;
	unsigned bps = bs[11] | bs[12] << 8, spc = bs[13], reserved = bs[14] | bs[15] << 8, fats = bs[16];
	unsigned roots = ((bs[17] | bs[18] << 8) * 32 + 511) / 512, spf = bs[22] | bs[23] << 8;
	long long total = bs[19] | bs[20] << 8;
	if (!total)
		total = le32(bs + 32);
	if (bps != 512 || !spc || total != psize)
		return start;
	long long clusters = (grown - reserved - (long long)fats * spf - roots) / spc;
	if (clusters + 2 > (long long)spf * 256 || clusters > 65524)
		return start;
	char layout[64];
	snprintf(layout, sizeof layout, "%lld,%lld,e\n", pstart, grown);
	char *resize[] = { "/usr/bin/sfdisk", "-N", "1", "--no-reread", "-q", (char *)d, NULL };
	if (run_cmd(resize, NULL, layout, NULL, 0, 0) != 0)
		return start;
	char *upd[] = { "/usr/bin/partx", "-u", (char *)d, NULL };
	run_cmd(upd, NULL, NULL, NULL, 0, 0);
	bs[19] = bs[20] = 0;
	for (int i = 0; i < 4; i++)
		bs[32 + i] = grown >> (8 * i);
	int fd = open(d, O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (pwrite(fd, bs, 512, pstart * 512) == 512)
			fsync(fd);
		close(fd);
	}
	return start + 32 * 2048;
}

// make_data makes the THDATA partition for persistence on a Tiny Hat stick: partition 3, on the rest of the drive,
// only when the boot partition is partition 2 and partition 1 is the EFI or FAT partition of a Tiny Hat image.
// When there is room, the FreeDOS drive (partition 1) first grows by 32 MiB.
static const char *make_data(void)
{
	char part[PATH_MAX], d[PATH_MAX];
	part_num(2, part, sizeof part);
	if (!exists("/usr/bin/mkfs.xfs") || strcmp(part, dev) || !is_tinyhat_disk(disk))
		return "not a Tiny Hat drive";
	int t = part_type(1);
	if (t != 0xef && t != 0x0c && t != 0x0e)
		return "not a Tiny Hat drive";
	int count = partition_count();
	tell("Tiny Hat: creating persistent storage on the rest of the drive (one time only)");
	say("msg Creating persistent storage (one time only)");
	say("progress 5");
	snprintf(d, sizeof d, "/dev/%s", disk);
	if (count == 2) {
		char out[4096];
		char *free_args[] = { "/usr/bin/sfdisk", "-F", "-q", d, NULL };
		run_cmd(free_args, NULL, NULL, out, sizeof out, 0);
		trim(out);
		char *last = strrchr(out, '\n');
		last = last ? last + 1 : out;
		long long start, end, sectors;
		if (sscanf(last, "%lld %lld %lld", &start, &end, &sectors) != 3)
			return "no free space";
		if (sectors / 2048 < 64)
			return "less than 64 MiB free";
		if (sectors / 2048 >= 64 + 32)
			start = grow_dos(d, start);
		char layout[64];
		snprintf(layout, sizeof layout, "%lld,,L\n", start);
		char *append[] = { "/usr/bin/sfdisk", "--append", "--no-reread", "-q", d, NULL };
		if (run_cmd(append, NULL, layout, NULL, 0, 0) != 0)
			return "sfdisk failed";
		char *add[] = { "/usr/bin/partx", "-a", d, NULL }, *upd[] = { "/usr/bin/partx", "-u", d, NULL };
		if (run_cmd(add, NULL, NULL, NULL, 0, 0) != 0)
			run_cmd(upd, NULL, NULL, NULL, 0, 0);
	} else if (count != 3)
		return "unexpected partitions";
	part[0] = 0;
	for (int i = 0; i < 50; i++) {
		part_num(3, part, sizeof part);
		if (part[0] && is_block(part))
			break;
		msleep(100);
	}
	if (!part[0] || !is_block(part))
		return "partition 3 did not appear";
	if (part_type(3) != 0x83)
		return "partition 3 is not a Linux partition";
	char out[256];
	char *wipe[] = { "/usr/bin/wipefs", "-n", part, NULL };
	if (run_cmd(wipe, NULL, NULL, out, sizeof out, 1) != 0)
		return "could not check that partition 3 is empty";
	if (out[0])
		return "partition 3 is not empty";
	say("progress 35");
	say("msg Formatting persistent storage");
	char *mkfs[] = { "/usr/bin/mkfs.xfs", "-q", "-f", "-K", "-l", "size=16m", "-L", "THDATA", part, NULL };
	char *env[] = { "PATH=/usr/bin:/bin", "TEST_DIR=1", "TEST_DEV=1", "QA_CHECK_FS=xfs", NULL };
	if (run_cmd(mkfs, env, NULL, NULL, 0, 0) != 0)
		return "mkfs.xfs failed";
	if (do_mount(part, "/run/tinyhat/data", "xfs", "noatime") != 0)
		return strerror(errno);
	write_file("/run/tinyhat/data/.tinyhat-seed", "");
	umount("/run/tinyhat/data");
	say("progress 90");
	say("progress 100");
	return NULL;
}

// host_mount mounts a partition of another operating system at /run/tinyhat/host
static int host_mount(const char *d, const char *opts)
{
	const char *t = fs_type(d);
	char o[128];
	snprintf(o, sizeof o, "%s", opts);
	if (!strcmp(t, "vfat"))
		strcat(o, ",flush,iocharset=iso8859-1,utf8");
	else if (!strcmp(t, "ntfs"))
		t = "ntfs3";
	else if (strcmp(t, "ext4") && strcmp(t, "xfs") && strcmp(t, "exfat"))
		return 0;
	return do_mount(d, "/run/tinyhat/host", t, o) == 0;
}

// hibernated tells if the operating system on a partition is hibernated, so that it must not be written to
static int hibernated(const char *d)
{
	const char *t = fs_type(d);
	unsigned char b[4];
	if (!strcmp(t, "ext4"))
		return read_at(d, 1120, b, 4) && (le32(b) & 4);
	if (!strcmp(t, "ntfs") && read_at("/run/tinyhat/host/hiberfil.sys", 0, b, 4))
		return !memcmp(b, "hibr", 4) || !memcmp(b, "HIBR", 4) || !memcmp(b, "wake", 4) || !memcmp(b, "WAKE", 4);
	return 0;
}

// sleeping_os tells if an operating system on a fixed disk is hibernated, or shut down with Windows fast startup, so
// that none of the partitions on the fixed disks may be written to: a Linux hibernation image in a swap partition, or
// a hibernation file in the root of an NTFS partition
static int sleeping_os(void)
{
	static const char *const sigs[] = { "S1SUSPEND", "S2SUSPEND", "ULSUSPEND", "LINHIB0001" };
	static const char *const hib[] = { "hibr", "HIBR", "wake", "WAKE" };
	struct dirent **disks, **parts;
	int ndisks = list_dir("/sys/block", &disks), found = 0;
	for (int i = 0; i < ndisks && !found; i++) {
		const char *n = disks[i]->d_name;
		if (!strcmp(n, disk) || removable(n) || skipped_disk(n, 1))
			continue;
		char p[PATH_MAX];
		snprintf(p, sizeof p, "/sys/block/%s", n);
		int nparts = list_dir(p, &parts);
		for (int j = 0; j < nparts && !found; j++) {
			if (!is_partition(n, parts[j]->d_name))
				continue;
			char d[PATH_MAX];
			unsigned char b[10];
			snprintf(d, sizeof d, "/dev/%s", parts[j]->d_name);
			if (!is_block(d))
				continue;
			for (long off = 4096; off <= 65536 && !found; off *= 2)
				if (read_at(d, off - 10, b, 10))
					for (size_t k = 0; k < sizeof sigs / sizeof *sigs; k++)
						if (!memcmp(b, sigs[k], strlen(sigs[k])))
							found = 1;
			if (found || strcmp(fs_type(d), "ntfs"))
				continue;
			mkdir_all("/run/tinyhat/probe");
			if (do_mount(d, "/run/tinyhat/probe", "ntfs3", "ro") != 0)
				continue;
			if (read_at("/run/tinyhat/probe/hiberfil.sys", 0, b, 4))
				for (size_t k = 0; k < sizeof hib / sizeof *hib; k++)
					if (!memcmp(b, hib[k], 4))
						found = 1;
			umount("/run/tinyhat/probe");
		}
		free_list(parts, nparts);
	}
	free_list(disks, ndisks);
	return found;
}

static int host_writable(void)
{
	char *o = mount_field("/run/tinyhat/host", 3);
	int rw = o && starts(o, "rw");
	free(o);
	return rw;
}

// find_save_file finds tinyhat/config.img (XFS, labeled THCONFIG) on a fixed disk that is not the boot disk, and
// mounts it at /run/tinyhat/data, with its partition mounted read-write at /run/tinyhat/host
static int find_save_file(void)
{
	struct dirent **disks, **parts;
	int ndisks = list_dir("/sys/block", &disks), found = 0, done = 0;
	for (int i = 0; i < ndisks && !done; i++) {
		const char *n = disks[i]->d_name;
		if (!strcmp(n, disk) || removable(n) || skipped_disk(n, 1))
			continue;
		char p[PATH_MAX];
		snprintf(p, sizeof p, "/sys/block/%s", n);
		int nparts = list_dir(p, &parts);
		for (int j = 0; j < nparts && !done; j++) {
			if (!is_partition(n, parts[j]->d_name))
				continue;
			char d[PATH_MAX], label[24];
			snprintf(d, sizeof d, "/dev/%s", parts[j]->d_name);
			if (!is_block(d))
				continue;
			const char *t = fs_type(d), *opts = "ro";
			if (!strcmp(t, "ext4"))
				opts = "ro,noload";
			else if (!strcmp(t, "xfs"))
				opts = "ro,norecovery";
			else if (strcmp(t, "vfat") && strcmp(t, "exfat") && strcmp(t, "ntfs"))
				continue;
			if (!host_mount(d, opts))
				continue;
			const char *f = "/run/tinyhat/host/tinyhat/config.img";
			fs_label(f, label);
			if (exists(f) && !strcmp(label, "THCONFIG") && !hibernated(d)) {
				done = 1;
				umount("/run/tinyhat/host");
				if (sleeping_os()) {
					tell("Tiny Hat: another operating system on this machine is hibernated (or uses Windows fast "
					     "startup), so nothing is saved to this machine this time");
					break;
				}
				if (!host_mount(d, "noatime"))
					break;
				if (host_writable() && mount_loop(f, "/run/tinyhat/data", "xfs", "noatime,lazytime") == 0)
					found = 1;
				else
					umount("/run/tinyhat/host");
				break;
			}
			umount("/run/tinyhat/host");
		}
		free_list(parts, nparts);
	}
	free_list(disks, ndisks);
	return found;
}

// install_shutdown puts this program at /run/initramfs/shutdown, which systemd runs at power off, to unmount the
// save file and the partition it is on
static void install_shutdown(void)
{
	int in = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
	if (in < 0)
		return;
	mkdir_all("/run/initramfs");
	int out = open("/run/initramfs/shutdown", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
	char buf[65536];
	ssize_t n;
	while (out >= 0 && (n = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, n) != n)
			break;
	close(in);
	if (out >= 0)
		close(out);
}

// reboot_now syncs and reboots, halts or powers off
static void start_splash(void)
{
	glob_t cards;
	if (!quiet || !splash || glob("/dev/dri/card*", 0, NULL, &cards))
		return;
	char *args[] = { "/bin/tinyhat-splash", NULL };
	globfree(&cards);
	run_cmd(args, NULL, NULL, NULL, 0, 0);
}

static void reboot_now(unsigned int cmd)
{
	sync();
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
}

static void watch_boot_disk(const char *dev)
{
	char path[PATH_MAX], disk[PATH_MAX];
	snprintf(path, sizeof path, "/sys/class/block/%s", base_name(dev));
	if (!realpath(path, disk))
		return;
	snprintf(path, sizeof path, "%s/partition", disk);
	if (exists(path))
		*strrchr(disk, '/') = '\0';
	int fd = open(disk, O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return;
	int run = open("/run", O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (run < 0 || fork() != 0) {
		close(fd);
		if (run >= 0)
			close(run);
		return;
	}
	setsid();
	int disk_fd = fcntl(fd, F_DUPFD, 16), run_fd = fcntl(run, F_DUPFD, 16);
	if (disk_fd >= 0 && run_fd >= 0 && access("/bin/tinyhat-stick", X_OK) == 0) {
		dup2(disk_fd, 3);
		dup2(run_fd, 4);
		for (int i = 0; i < 1024; i++)
			if (i != 3 && i != 4)
				close(i);
		execl("/bin/tinyhat-stick", "tinyhat-stick", (char *)NULL);
		fd = 3;
		run = 4;
	}
	prctl(PR_SET_NAME, "tinyhat-stick");
	mlockall(MCL_CURRENT | MCL_FUTURE);
	for (int i = 0; i < 1024; i++)
		if (i != fd && i != run)
			close(i);
	struct stat st;
	while (!fstatat(fd, "dev", &st, 0))
		msleep(500);
	for (;; msleep(200)) {
		unsigned int cmd = !fstatat(run, "tinyhat/stick/poweroff", &st, 0) ? LINUX_REBOOT_CMD_POWER_OFF
				   : !fstatat(run, "tinyhat/stick/reboot", &st, 0) ? LINUX_REBOOT_CMD_RESTART
				   : 0;
		if (cmd)
			syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
	}
}

static int by_path_desc(const void *a, const void *b)
{
	return strcmp(*(char *const *)b, *(char *const *)a);
}

// shutdown_helper unmounts what is left of the old root (/oldroot), deepest first, and its loop devices, and then
// reboots, halts or powers off (argv[1]), like systemd-shutdown's own final step
static void shutdown_helper(int argc, char **argv)
{
	mkdir("/proc", 0755);
	mkdir("/sys", 0755);
	mkdir("/dev", 0755);
	if (!exists("/proc/mounts"))
		mount("proc", "/proc", "proc", 0, NULL);
	if (!exists("/dev/null"))
		mount("dev", "/dev", "devtmpfs", 0, NULL);
	if (!exists("/sys/block"))
		mount("sys", "/sys", "sysfs", 0, NULL);
	sync();
	for (int round = 0; round < 6; round++) {
		char *all = read_string("/proc/mounts"), *old[512];
		int n = 0;
		for (char *save = NULL, *line = strtok_r(all, "\n", &save); line && n < 512; line = strtok_r(NULL, "\n", &save)) {
			char *s2 = NULL, *f0 = strtok_r(line, " ", &s2), *f1 = f0 ? strtok_r(NULL, " ", &s2) : NULL;
			if (f1 && starts(f1, "/oldroot"))
				old[n++] = f1;
		}
		if (n == 0) {
			free(all);
			break;
		}
		qsort(old, n, sizeof *old, by_path_desc);
		for (int i = 0; i < n; i++)
			if (umount(old[i]) != 0)
				mount("", old[i], "", MS_REMOUNT | MS_RDONLY, NULL);
		free(all);
		struct dirent **list;
		int count = list_dir("/sys/block", &list);
		for (int i = 0; i < count; i++) {
			char p[PATH_MAX];
			snprintf(p, sizeof p, "/sys/block/%s/loop/backing_file", list[i]->d_name);
			if (!starts(list[i]->d_name, "loop") || !exists(p))
				continue;
			snprintf(p, sizeof p, "/dev/%s", list[i]->d_name);
			int fd = open(p, O_RDONLY | O_CLOEXEC);
			if (fd >= 0) {
				ioctl(fd, LOOP_CLR_FD, 0);
				close(fd);
			}
		}
		free_list(list, count);
	}
	unsigned int cmd = LINUX_REBOOT_CMD_POWER_OFF;
	if (argc > 1 && !strcmp(argv[1], "reboot"))
		cmd = LINUX_REBOOT_CMD_RESTART;
	else if (argc > 1 && !strcmp(argv[1], "halt"))
		cmd = LINUX_REBOOT_CMD_HALT;
	reboot_now(cmd);
}

// guru shows the guru meditation screen with the error and the last kernel messages, and restarts or powers off.
// With retry, any other key returns, to look for the boot medium again.
static void guru(const char *what, int retry)
{
	say("quit");
	static char buf[1 << 16];
	int n = klogctl(3, buf, sizeof buf - 1);
	if (n < 0)
		n = 0;
	buf[n] = 0;
	while (n > 0 && buf[n - 1] == '\n')
		buf[--n] = 0;
	char *start = buf;
	int lines = 0;
	for (char *p = buf + n; p > buf; p--)
		if (p[-1] == '\n' && ++lines == 30) {
			start = p;
			break;
		}
	FILE *f = fopen("/run/guru.log", "we");
	if (f) {
		fprintf(f, "%s%s%s\n", start, *start ? "\n" : "", what);
		fclose(f);
	}
	char title[1024];
	snprintf(title, sizeof title, "Tiny Hat could not start: %s", what);
	for (;;) {
		int code = -1;
		if (exists("/bin/tinyhat-guru")) {
			char *args[] = { "/bin/tinyhat-guru", title, "2", "/run/guru.log",
				retry ? "Enter=Try again,R=Restart,P=Power off" : "Enter=Restart,P=Power off", NULL };
			code = run_cmd(args, NULL, NULL, NULL, 0, 0);
			if (code < 0)
				code = 0;
		} else {
			printf("%s\n", title);
			fflush(stdout);
			msleep(10000);
		}
		if (code == 'r' || (code == '\n' && !retry))
			reboot_now(LINUX_REBOOT_CMD_RESTART);
		else if (code == 'p')
			reboot_now(LINUX_REBOOT_CMD_POWER_OFF);
		if (retry)
			return;
	}
}

// mount_ram_layer mounts the tmpfs for files written while running, leaving a reserve of RAM for programs,
// so that filling it ends in a full disk instead of running out of memory
static void mount_ram_layer(const char *name)
{
	long long mem = mem_total(), reserve = mem / 4 > 192 * MIB ? mem / 4 : 192 * MIB, size = mem - reserve;
	char opts[64];
	if (size < 64 * MIB)
		size = 64 * MIB;
	snprintf(opts, sizeof opts, "size=%lldk,mode=0755", size / 1024);
	do_mount(name, "/run/tinyhat/rw", "tmpfs", opts);
}

// crashlog_setup finds the blocks of the crash log file that the image reserves on the boot partition, so that a crash
// report can be written straight to them later without touching the file system. A report not shown yet goes to the
// crash log viewer and is marked as seen
static void crashlog_setup(void)
{
	static const char fresh[] = "TINYHAT CRASH 1 NEW \n", seen[] = "TINYHAT CRASH 1 SEEN\n";
	static _Alignas(struct fiemap) unsigned char map[sizeof(struct fiemap) + 2 * sizeof(struct fiemap_extent)];
	struct fiemap *f = (struct fiemap *)map;
	struct fiemap_extent *e = f->fm_extents;
	struct stat st;
	static char buf[65536];
	int fd = open("/run/tinyhat/boot/tinyhat/crash.log", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	memset(map, 0, sizeof map);
	f->fm_length = ~0ULL;
	f->fm_flags = FIEMAP_FLAG_SYNC;
	f->fm_extent_count = 2;
	unsigned bad = FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC | FIEMAP_EXTENT_ENCODED | FIEMAP_EXTENT_DATA_ENCRYPTED |
		       FIEMAP_EXTENT_NOT_ALIGNED | FIEMAP_EXTENT_DATA_INLINE | FIEMAP_EXTENT_DATA_TAIL | FIEMAP_EXTENT_UNWRITTEN;
	if (fstat(fd, &st) != 0 || st.st_size < 4096 || st.st_size > (off_t)sizeof buf || st.st_size % 4096 ||
	    ioctl(fd, FS_IOC_FIEMAP, f) != 0 || f->fm_mapped_extents != 1 || e[0].fe_logical != 0 ||
	    e[0].fe_length < (unsigned long long)st.st_size || (e[0].fe_flags & bad) || e[0].fe_physical % 4096) {
		close(fd);
		return;
	}
	ssize_t n = read(fd, buf, (size_t)st.st_size);
	close(fd);
	if (n == st.st_size && !memcmp(buf, fresh, sizeof fresh - 1)) {
		size_t len = (size_t)n;
		while (len > sizeof fresh - 1 && (buf[len - 1] == ' ' || buf[len - 1] == '\n'))
			len--;
		mkdir_all("/newroot/var/lib/tinyhat/crashlogs");
		int out = open("/newroot/var/lib/tinyhat/crashlogs/stick-crash.txt", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (out >= 0) {
			if (write(out, buf + sizeof fresh - 1, len - (sizeof fresh - 1)) < 0 || write(out, "\n", 1) < 0)
				unlink("/newroot/var/lib/tinyhat/crashlogs/stick-crash.txt");
			close(out);
		}
		int bd = open(dev, O_WRONLY | O_CLOEXEC);
		if (bd >= 0) {
			if (pwrite(bd, seen, sizeof seen - 1, (off_t)e[0].fe_physical) == (ssize_t)(sizeof seen - 1))
				fsync(bd);
			close(bd);
		}
	}
	char where[PATH_MAX + 64];
	snprintf(where, sizeof where, "%s %llu %lld\n", dev, (unsigned long long)e[0].fe_physical, (long long)st.st_size);
	write_file("/run/tinyhat/crashlog", where);
}

static int has_pci_class(const char *prefix)
{
	glob_t g;
	int found = 0;
	if (glob("/sys/bus/pci/devices/*/class", 0, NULL, &g))
		return 0;
	for (size_t i = 0; i < g.gl_pathc && !found; i++) {
		char *class = read_string(g.gl_pathv[i]);
		found = starts(class, prefix);
		free(class);
	}
	globfree(&g);
	return found;
}

static void load_modules(int late)
{
	FILE *f = fopen("/modules/order", "re");
	if (!f)
		return;
	char line[256], path[PATH_MAX];
	while (fgets(line, sizeof line, f)) {
		trim(line);
		char *name = strchr(line, ' ');
		if (!name)
			continue;
		*name++ = 0;
		if (late ? strcmp(line, "late") != 0 : !has_pci_class(line))
			continue;
		snprintf(path, sizeof path, "/modules/%s.ko", name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		syscall(SYS_finit_module, fd, "", 0);
		close(fd);
	}
	fclose(f);
}

// copy_file copies the root file system to RAM in 8 MiB pieces, telling the splash how far it got
static int copy_file(const char *src, const char *dst)
{
	int in = open(src, O_RDONLY | O_CLOEXEC);
	struct stat st;
	if (in < 0 || fstat(in, &st) < 0)
		return -1;
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (out < 0) {
		close(in);
		return -1;
	}
	char *buf = malloc(8 * MIB);
	long long chunks = (st.st_size + 8 * MIB - 1) / (8 * MIB), i = 0;
	int rc = buf ? 0 : -1;
	if (chunks < 1)
		chunks = 1;
	while (rc == 0) {
		ssize_t n = 0, r;
		while (n < 8 * MIB && (r = read(in, buf + n, 8 * MIB - n)) > 0)
			n += r;
		if (r < 0) {
			rc = -1;
			break;
		}
		if (n == 0)
			break;
		for (ssize_t w = 0; w < n; w += r)
			if ((r = write(out, buf + w, n - w)) <= 0) {
				rc = -1;
				break;
			}
		i++;
		say("progress %lld", i * 100 / chunks > 100 ? 100 : i * 100 / chunks);
		if (n < 8 * MIB)
			break;
	}
	free(buf);
	close(in);
	if (close(out) != 0)
		rc = -1;
	return rc;
}

// sfs_time is the creation time in the squashfs superblock (offset 8), which names the persistent root directory
static uint32_t sfs_time(const char *img)
{
	unsigned char b[4];
	return read_at(img, 8, b, 4) ? le32(b) : 0;
}

// hypervisor tells if this is a virtual machine, where the disk is a file the host already caches, so that a copy to
// RAM would only cost memory and boot time
static int hypervisor(void)
{
	char *s = read_trimmed("/sys/hypervisor/type");
	int yes = s[0] != 0;
	free(s);
	static const char *const files[] = { "sys_vendor", "product_name", "bios_vendor" };
	static const char *const names[] = { "qemu", "kvm", "virtualbox", "innotek", "vmware", "virtual machine", "xen",
		"bochs", "parallels", "bhyve", "utm" };
	for (size_t i = 0; i < 3 && !yes; i++) {
		char p[PATH_MAX];
		snprintf(p, sizeof p, "/sys/class/dmi/id/%s", files[i]);
		s = read_string(p);
		for (char *c = s; *c; c++)
			if (*c >= 'A' && *c <= 'Z')
				*c += 'a' - 'A';
		for (size_t j = 0; j < sizeof names / sizeof *names && !yes; j++)
			yes = strstr(s, names[j]) != NULL;
		free(s);
	}
	if (!yes) {
		s = read_string("/proc/cpuinfo");
		for (char *save = NULL, *line = strtok_r(s, "\n", &save); line && !yes; line = strtok_r(NULL, "\n", &save)) {
			if (!starts(line, "flags"))
				continue;
			for (char *s2 = NULL, *t = strtok_r(line, " \t", &s2); t && !yes; t = strtok_r(NULL, " \t", &s2))
				yes = !strcmp(t, "hypervisor");
		}
		free(s);
	}
	return yes;
}

static long uptime_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_BOOTTIME, &ts);
	return ts.tv_sec;
}

// remove_tree removes what is in dir on the device dv (the initramfs), but not other file systems, like /newroot
static void remove_tree(const char *dir, dev_t dv)
{
	struct dirent **list;
	int n = list_dir(dir, &list);
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		struct stat st;
		snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", list[i]->d_name);
		if (lstat(p, &st) != 0 || st.st_dev != dv)
			continue;
		if (S_ISDIR(st.st_mode)) {
			remove_tree(p, dv);
			rmdir(p);
		} else
			unlink(p);
	}
	free_list(list, n);
}

static void remove_all(const char *path, dev_t dv)
{
	struct stat st;
	if (lstat(path, &st) != 0 || st.st_dev != dv)
		return;
	if (S_ISDIR(st.st_mode)) {
		struct dirent **list;
		int n = list_dir(path, &list);
		for (int i = 0; i < n; i++) {
			char p[PATH_MAX];
			snprintf(p, sizeof p, "%s/%s", path, list[i]->d_name);
			remove_all(p, dv);
		}
		free_list(list, n);
		rmdir(path);
	} else
		unlink(path);
}

// switch_root moves /run to the new root, frees the initramfs and runs init in the new root, as switch_root does
static void switch_root(const char *init)
{
	mkdir_all("/newroot/run");
	check(mount("/run", "/newroot/run", NULL, MS_MOVE, NULL), "could not move /run");
	umount("/sys");
	umount("/proc");
	struct stat st;
	if (stat("/", &st) == 0)
		remove_tree("/", st.st_dev);
	check(chdir("/newroot"), "could not enter the new root");
	check(mount(".", "/", NULL, MS_MOVE, NULL), "could not move the new root");
	check(chroot("."), "could not enter the new root");
	if (chdir("/") != 0)
		guru("could not enter the new root", 0);
	char *args[] = { (char *)init, NULL };
	execve(init, args, environ);
	char msg[1024];
	snprintf(msg, sizeof msg, "could not start %s: %s", init, strerror(errno));
	guru(msg, 0);
}

static int rpmvercmp(const char *a, const char *b)
{
	if (!strcmp(a, b))
		return 0;
	char *str1 = strdup(a), *str2 = strdup(b);
	char *one = str1, *two = str2, *ptr1 = str1, *ptr2 = str2;
	int ret = 0;
	while (*one && *two) {
		while (*one && !isalnum((unsigned char)*one))
			one++;
		while (*two && !isalnum((unsigned char)*two))
			two++;
		if (!*one || !*two)
			break;
		if ((one - ptr1) != (two - ptr2)) {
			ret = (one - ptr1) < (two - ptr2) ? -1 : 1;
			goto done;
		}
		ptr1 = one;
		ptr2 = two;
		int isnum = isdigit((unsigned char)*ptr1);
		if (isnum) {
			while (*ptr1 && isdigit((unsigned char)*ptr1))
				ptr1++;
			while (*ptr2 && isdigit((unsigned char)*ptr2))
				ptr2++;
		} else {
			while (*ptr1 && isalpha((unsigned char)*ptr1))
				ptr1++;
			while (*ptr2 && isalpha((unsigned char)*ptr2))
				ptr2++;
		}
		char old1 = *ptr1, old2 = *ptr2;
		*ptr1 = 0;
		*ptr2 = 0;
		if (one == ptr1) {
			ret = -1;
			goto done;
		}
		if (two == ptr2) {
			ret = isnum ? 1 : -1;
			goto done;
		}
		if (isnum) {
			while (*one == '0')
				one++;
			while (*two == '0')
				two++;
			size_t l1 = strlen(one), l2 = strlen(two);
			if (l1 != l2) {
				ret = l1 > l2 ? 1 : -1;
				goto done;
			}
		}
		int rc = strcmp(one, two);
		if (rc) {
			ret = rc < 0 ? -1 : 1;
			goto done;
		}
		*ptr1 = old1;
		one = ptr1;
		*ptr2 = old2;
		two = ptr2;
	}
	if (!*one && !*two)
		ret = 0;
	else if ((!*one && !isalpha((unsigned char)*two)) || isalpha((unsigned char)*one))
		ret = -1;
	else
		ret = 1;
done:
	free(str1);
	free(str2);
	return ret;
}

static void split_evr(char *evr, const char **epoch, const char **ver, const char **rel)
{
	char *s = evr, *v = evr;
	while (*s && isdigit((unsigned char)*s))
		s++;
	*epoch = "0";
	if (*s == ':' && s != evr) {
		*s = 0;
		*epoch = evr;
		v = s + 1;
	}
	*ver = v;
	char *dash = strrchr(v, '-');
	if (dash) {
		*dash = 0;
		*rel = dash + 1;
	} else {
		*rel = NULL;
	}
}

static int vercmp(const char *a, const char *b)
{
	if (!strcmp(a, b))
		return 0;
	char *x = strdup(a), *y = strdup(b);
	const char *e1, *v1, *r1, *e2, *v2, *r2;
	split_evr(x, &e1, &v1, &r1);
	split_evr(y, &e2, &v2, &r2);
	int ret = rpmvercmp(e1, e2);
	if (!ret)
		ret = rpmvercmp(v1, v2);
	if (!ret && r1 && r2)
		ret = rpmvercmp(r1, r2);
	free(x);
	free(y);
	return ret;
}

static char *desc_field(const char *desc, const char *key)
{
	char want[64];
	snprintf(want, sizeof want, "%%%s%%\n", key);
	const char *p = strstr(desc, want);
	if (!p || (p != desc && p[-1] != '\n'))
		return NULL;
	p += strlen(want);
	const char *end = strchr(p, '\n');
	return strndup(p, end ? (size_t)(end - p) : strlen(p));
}

struct pkg {
	char *name, *version;
};

static struct pkg *read_local_db(const char *root, size_t *count)
{
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s/var/lib/pacman/local", root);
	struct pkg *out = NULL;
	size_t n = 0;
	DIR *d = opendir(dir);
	if (!d) {
		*count = 0;
		return NULL;
	}
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || e->d_type != DT_DIR)
			continue;
		char path[PATH_MAX];
		snprintf(path, sizeof path, "%s/%s/desc", dir, e->d_name);
		char *desc = read_string(path);
		char *name = desc_field(desc, "NAME"), *version = desc_field(desc, "VERSION");
		free(desc);
		if (!name || !version) {
			free(name);
			free(version);
			continue;
		}
		out = realloc(out, (n + 1) * sizeof *out);
		out[n].name = name;
		out[n].version = version;
		n++;
	}
	closedir(d);
	*count = n;
	return out;
}

static const char *version_in(struct pkg *list, size_t n, const char *name)
{
	for (size_t i = 0; i < n; i++)
		if (!strcmp(list[i].name, name))
			return list[i].version;
	return NULL;
}

static void copy_xattrs(int from, int to)
{
	char names[4096];
	ssize_t len = flistxattr(from, names, sizeof names);
	for (ssize_t i = 0; i < len; i += strlen(names + i) + 1) {
		const char *n = names + i;
		if (starts(n, "trusted.overlay.") || starts(n, "user.overlay."))
			continue;
		char value[4096];
		ssize_t vl = fgetxattr(from, n, value, sizeof value);
		if (vl >= 0)
			fsetxattr(to, n, value, (size_t)vl, 0);
	}
}

static int clone_file(const char *src, const char *dst, const struct stat *st)
{
	int in = open(src, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (in < 0)
		return -1;
	int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (out < 0) {
		close(in);
		return errno == EEXIST ? 0 : -1;
	}
	int ok = ioctl(out, FICLONE, in) == 0;
	if (!ok) {
		off_t left = st->st_size;
		while (left > 0) {
			ssize_t n = copy_file_range(in, NULL, out, NULL, (size_t)left, 0);
			if (n <= 0)
				break;
			left -= n;
		}
		ok = left == 0;
	}
	if (ok) {
		copy_xattrs(in, out);
		ok = fchown(out, st->st_uid, st->st_gid) == 0 && fchmod(out, st->st_mode & 07777) == 0;
		struct timespec t[2] = { st->st_atim, st->st_mtim };
		futimens(out, t);
	}
	close(in);
	close(out);
	if (!ok)
		unlink(dst);
	return ok ? 0 : -1;
}

static void make_parents(const char *from, const char *to, const char *rel)
{
	char part[PATH_MAX];
	snprintf(part, sizeof part, "%s", rel);
	for (char *s = part; (s = strchr(s, '/')); s++) {
		*s = 0;
		char a[PATH_MAX], b[PATH_MAX];
		snprintf(a, sizeof a, "%s/%s", from, part);
		snprintf(b, sizeof b, "%s/%s", to, part);
		struct stat st;
		if (!exists(b) && lstat(a, &st) == 0 && S_ISDIR(st.st_mode) && mkdir(b, st.st_mode & 07777) == 0) {
			if (lchown(b, st.st_uid, st.st_gid) == 0)
				chmod(b, st.st_mode & 07777);
		}
		*s = '/';
	}
}

static int carry_path(const char *from, const char *to, const char *rel)
{
	char src[PATH_MAX], dst[PATH_MAX];
	snprintf(src, sizeof src, "%s/%s", from, rel);
	snprintf(dst, sizeof dst, "%s/%s", to, rel);
	struct stat st;
	if (lstat(src, &st) != 0)
		return 0;
	make_parents(from, to, rel);
	if (S_ISREG(st.st_mode))
		return clone_file(src, dst, &st);
	if (S_ISLNK(st.st_mode)) {
		char target[PATH_MAX];
		ssize_t n = readlink(src, target, sizeof target - 1);
		if (n < 0)
			return -1;
		target[n] = 0;
		if (symlink(target, dst) != 0 && errno != EEXIST)
			return -1;
		if (lchown(dst, st.st_uid, st.st_gid) != 0)
			return -1;
		struct timespec t[2] = { st.st_atim, st.st_mtim };
		utimensat(AT_FDCWD, dst, t, AT_SYMLINK_NOFOLLOW);
	}
	return 0;
}

static int shadows_base(const char *list, const char *lower)
{
	char *copy = strdup(list), *save = NULL;
	int found = 0;
	for (char *line = strtok_r(copy, "\n", &save); line && *line != '%' && !found; line = strtok_r(NULL, "\n", &save)) {
		size_t len = strlen(line);
		char path[PATH_MAX];
		snprintf(path, sizeof path, "%s/%s", lower, line);
		found = len && line[len - 1] != '/' && exists(path);
	}
	free(copy);
	return found;
}

static int carry_packages(const char *old_upper, const char *new_upper, const char *lower)
{
	size_t nlower, nold;
	struct pkg *have = read_local_db(lower, &nlower);
	struct pkg *had = read_local_db(old_upper, &nold);
	int carried = 0;
	for (size_t i = 0; i < nold; i++) {
		const char *v = version_in(have, nlower, had[i].name);
		if (v && vercmp(v, had[i].version) >= 0)
			continue;
		char entry[PATH_MAX], path[PATH_MAX];
		snprintf(entry, sizeof entry, "var/lib/pacman/local/%s-%s", had[i].name, had[i].version);
		snprintf(path, sizeof path, "%s/%s/files", old_upper, entry);
		char *files = read_string(path);
		char *list = strstr(files, "%FILES%\n");
		int ok = 1;
		if (list && shadows_base(list + 8, lower)) {
			free(files);
			continue;
		}
		if (list) {
			list += 8;
			for (char *line = strtok(list, "\n"); line && *line != '%'; line = strtok(NULL, "\n")) {
				size_t len = strlen(line);
				if (len && line[len - 1] != '/' && carry_path(old_upper, new_upper, line) != 0)
					ok = 0;
			}
		}
		free(files);
		DIR *d;
		snprintf(path, sizeof path, "%s/%s", old_upper, entry);
		if (ok && (d = opendir(path))) {
			struct dirent *e;
			while ((e = readdir(d))) {
				if (e->d_name[0] == '.')
					continue;
				char rel[PATH_MAX];
				snprintf(rel, sizeof rel, "%s/%s", entry, e->d_name);
				if (carry_path(old_upper, new_upper, rel) != 0)
					ok = 0;
			}
			closedir(d);
		}
		if (ok)
			carried++;
	}
	for (size_t i = 0; i < nlower; i++) {
		free(have[i].name);
		free(have[i].version);
	}
	for (size_t i = 0; i < nold; i++) {
		free(had[i].name);
		free(had[i].version);
	}
	free(have);
	free(had);
	return carried;
}

static void carry_from_previous(const char *root, const char *up, const char *lower)
{
	glob_t g;
	if (glob("/run/tinyhat/data/root-[0-9]*", 0, NULL, &g) != 0)
		return;
	char best[PATH_MAX] = "";
	unsigned long long best_b = 0, best_l = 0;
	for (size_t i = 0; i < g.gl_pathc; i++) {
		const char *name = base_name(g.gl_pathv[i]);
		unsigned long long b = 0, l = 0;
		if (!strcmp(name, root) || sscanf(name, "root-%llu-%llu", &b, &l) < 1)
			continue;
		if (!best[0] || b > best_b || (b == best_b && l > best_l)) {
			snprintf(best, sizeof best, "%s/upper", g.gl_pathv[i]);
			best_b = b;
			best_l = l;
		}
	}
	globfree(&g);
	if (!best[0] || !exists(best))
		return;
	const char *view = lower;
	if (strchr(lower, ':')) {
		char opts[PATH_MAX * 3];
		snprintf(opts, sizeof opts, "lowerdir=%s", lower);
		mkdir_all("/run/tinyhat/newbase");
		if (do_mount("overlay", "/run/tinyhat/newbase", "overlay", opts) != 0)
			return;
		view = "/run/tinyhat/newbase";
	}
	tell("Tiny Hat: keeping the installed programs for the new version...");
	int n = carry_packages(best, up, view);
	if (view != lower)
		umount2(view, MNT_DETACH);
	char msg[128];
	snprintf(msg, sizeof msg, "Tiny Hat: kept %d installed packages", n);
	tell(msg);
}

int main(int argc, char **argv)
{
	if (!strcmp(base_name(argv[0]), "shutdown")) {
		shutdown_helper(argc, argv);
		return 0;
	}
	setenv("PATH", "/usr/bin:/bin", 1);
	do_mount("dev", "/dev", "devtmpfs", "mode=0755,nosuid");
	do_mount("proc", "/proc", "proc", "nosuid,nodev,noexec");
	do_mount("sys", "/sys", "sysfs", "nosuid,nodev,noexec");
	do_mount("run", "/run", "tmpfs", "mode=0755,nosuid,nodev");

	char label[64] = "TINYHAT", uuid[40] = "", init[PATH_MAX] = SYSTEMD, mode[32] = "stick";
	const char *toram = "auto";
	int persist = 1, reset = 0;
	char *cmdline = read_string("/proc/cmdline");
	for (char *save = NULL, *arg = strtok_r(cmdline, " \t\n", &save); arg; arg = strtok_r(NULL, " \t\n", &save)) {
		char *v = strchr(arg, '=');
		size_t klen = v ? (size_t)(v - arg) : strlen(arg);
		v = v ? v + 1 : "";
		if (klen == 13 && starts(arg, "tinyhat.label"))
			snprintf(label, sizeof label, "%s", v);
		else if (klen == 12 && starts(arg, "tinyhat.uuid"))
			snprintf(uuid, sizeof uuid, "%s", v);
		else if (klen == 4 && starts(arg, "init"))
			snprintf(init, sizeof init, "%s", v);
		else if (!strcmp(arg, "tinyhat.toram") || !strcmp(arg, "tinyhat.toram=1"))
			toram = "1";
		else if (!strcmp(arg, "tinyhat.toram=0"))
			toram = "0";
		else if (!strcmp(arg, "tinyhat.nopersist"))
			persist = 0;
		else if (!strcmp(arg, "tinyhat.reset"))
			reset = 1;
		else if (klen == 15 && starts(arg, "tinyhat.persist"))
			snprintf(mode, sizeof mode, "%s", v);
		else if (!strcmp(arg, "quiet"))
			quiet = 1;
		else if (!strcmp(arg, "tinyhat.nosplash"))
			splash = 0;
	}
	free(cmdline);
	load_modules(0);
	start_splash();
	if (strcmp(init, SYSTEMD))
		write_file("/proc/sys/kernel/ctrl-alt-del", "1\n");

	// The boot medium: wait up to 30 seconds for it, then tell, and wait again
	int from_iso = !uuid[0] || strlen(uuid) == 22;
	for (long started = uptime_s(), deadline = started + 30, any = 0, restart = 0;; msleep(200)) {
		long waited = uptime_s() - started;
		if (!any && waited >= 10) {
			any = restart = 1;
			load_modules(1);
		}
		find_label(label, any ? NULL : uuid, NULL, dev, sizeof dev);
		if (dev[0])
			break;
		find_cd(any ? NULL : uuid, dev, sizeof dev);
		if (dev[0])
			break;
		if (from_iso && waited >= 2) {
			find_iso(any ? NULL : uuid, waited >= 6, restart, dev, sizeof dev);
			restart = 0;
			if (dev[0])
				break;
		}
		if (uptime_s() >= deadline) {
			char msg[256];
			snprintf(msg, sizeof msg, "no partition, USB stick, CDROM or ISO file with %s was found", label);
			guru(msg, 1);
			start_splash();
			deadline = uptime_s() + 30;
			restart = 1;
		}
	}
	if (!medium[0])
		snprintf(medium, sizeof medium, "%s", dev);
	static const char *const dirs[] = { "/run/tinyhat/boot", "/run/tinyhat/lower", "/run/tinyhat/rw",
		"/run/tinyhat/data", "/run/tinyhat/host", "/newroot" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
		mkdir_all(dirs[i]);
	char msg[PATH_MAX + 64];
	if (!exists("/run/tinyhat/boot/tinyhat/root.sfs")) {
		snprintf(msg, sizeof msg, "could not mount %s", dev);
		check(do_mount(dev, "/run/tinyhat/boot", "xfs", "ro,noatime"), msg);
	}
	const char *img = "/run/tinyhat/boot/tinyhat/root.sfs";
	if (exists("/run/tinyhat/boot/tinyhat/layout"))
		copy_file("/run/tinyhat/boot/tinyhat/layout", "/run/tinyhat/layout");
	if (!strcmp(toram, "auto")) {
		struct stat st;
		long long mem = mem_total(), keep = mem * 2 / 5 > 250 * MIB ? mem * 2 / 5 : 250 * MIB;
		toram = stat(img, &st) == 0 && mem >= st.st_size + keep && !hypervisor() ? "1" : "0";
	}
	if (!strcmp(toram, "1")) {
		tell("Tiny Hat: copying the system to RAM, this takes a moment...");
		mount_ram_layer("ram");
		say("msg Copying Tiny Hat to RAM");
		if (copy_file(img, "/run/tinyhat/rw/root.sfs") == 0) {
			img = "/run/tinyhat/rw/root.sfs";
			write_file("/run/tinyhat/toram", "");
		} else
			unlink("/run/tinyhat/rw/root.sfs");
		say("progress -1");
		say("msg");
	} else
		mount_ram_layer("rw");
	snprintf(msg, sizeof msg, "could not mount %s", img);
	check(mount_loop(img, "/run/tinyhat/lower", "squashfs", "ro"), msg);

	// Persistence: on the boot disk (a THDATA partition), or in a save file on another disk
	const char *name = base_name(dev);
	char p[PATH_MAX], r[PATH_MAX], data[PATH_MAX];
	snprintf(p, sizeof p, "/sys/class/block/%s/..", name);
	resolve(p, r, sizeof r);
	snprintf(disk, sizeof disk, "%s", base_name(r));
	snprintf(p, sizeof p, "/sys/class/block/%s/partition", name);
	snprintf(r, sizeof r, "/sys/block/%s", disk);
	if (!exists(p) || !exists(r))
		persist = 0;
	if (!mode[0] || !strcmp(mode, "stick")) {
		if (removable(disk) || is_tinyhat_disk(disk))
			where = "disk";
	} else if (!strcmp(mode, "machine"))
		where = removable(disk) ? "file" : "disk";
	if (!persist)
		where = "";
	if (!strcmp(where, "disk")) {
		find_label("THDATA", NULL, disk, data, sizeof data);
		if (!data[0]) {
			const char *err = make_data();
			if (err) {
				snprintf(msg, sizeof msg, "Tiny Hat: no persistent storage: %s", err);
				tell(msg);
			}
			say("progress -1");
			say("msg");
		}
	}
	find_label("THDATA", NULL, disk, data, sizeof data);
	if (!strcmp(where, "disk") && data[0] && strcmp(data, dev)) {
		if (do_mount(data, "/run/tinyhat/data", fs_type(data), "noatime,lazytime") != 0)
			where = "";
	} else if (!strcmp(where, "file") && find_save_file())
		install_shutdown();
	else
		where = "";
	if (reset && where[0] && mounted("/run/tinyhat/data")) {
		say("msg Erasing the saved packages, files and settings");
		struct dirent **list = NULL;
		struct stat ds;
		int n = stat("/run/tinyhat/data", &ds) == 0 ? list_dir("/run/tinyhat/data", &list) : 0;
		for (int i = 0; i < n; i++) {
			snprintf(p, sizeof p, "/run/tinyhat/data/%s", list[i]->d_name);
			remove_all(p, ds.st_dev);
		}
		free_list(list, n);
		write_file("/run/tinyhat/data/.tinyhat-seed", "");
		say("msg");
	}

	// The boot animation that was chosen, from the persistent data
	const char *anim = "/run/tinyhat/data/bootsplash/active";
	if (!exists(anim))
		anim = "/run/tinyhat/data/state/bootanim/hat";
	if (where[0] && exists(anim)) {
		char *b = read_string(anim);
		write_file("/run/tinyhat/bootsplash-active", b);
		free(b);
		if (is_fifo(SPLASH_FIFO)) {
			say("hat /run/tinyhat/lower %s", anim);
			for (int i = 0; i < 20 && !exists(SPLASH_FIFO ".hat"); i++)
				msleep(100);
		}
	}

	snprintf(p, sizeof p, "%u\n", sfs_time(img));
	write_file("/run/tinyhat/base", p);

	// The root: the squashfs under an overlay, with the changes kept in the persistent data (in a directory for this
	// build of the root file system, by its squashfs creation time) or else in RAM
	if (where[0]) {
		char root[64], up[PATH_MAX], work[PATH_MAX], opts[PATH_MAX * 4];
		snprintf(root, sizeof root, "root-%u", sfs_time(img));
		snprintf(up, sizeof up, "/run/tinyhat/data/%s/upper", root);
		snprintf(work, sizeof work, "/run/tinyhat/data/%s/work", root);
		int fresh = !exists(up);
		mkdir_all(up);
		mkdir_all(work);
		if (fresh)
			carry_from_previous(root, up, "/run/tinyhat/lower");
		snprintf(opts, sizeof opts, "lowerdir=/run/tinyhat/lower,upperdir=%s,workdir=%s", up, work);
		if (do_mount("overlay", "/newroot", "overlay", opts) == 0) {
			strcat(root, "\n");
			write_file("/run/tinyhat/persistroot", root);
			glob_t g;
			if (glob("/run/tinyhat/data/root-[0-9]*", 0, NULL, &g) == 0) {
				if (g.gl_pathc > 1)
					write_file("/run/tinyhat/upgraded", root);
				globfree(&g);
			}
		}
	}
	if (!exists("/run/tinyhat/persistroot")) {
		mkdir_all("/run/tinyhat/rw/upper");
		mkdir_all("/run/tinyhat/rw/work");
		char opts[PATH_MAX * 4];
		snprintf(opts, sizeof opts, "lowerdir=/run/tinyhat/lower,upperdir=/run/tinyhat/rw/upper,workdir=/run/tinyhat/rw/work");
		check(do_mount("overlay", "/newroot", "overlay", opts), "could not mount the overlay");
	}
	umount2("/run/tinyhat/lower", MNT_DETACH);
	umount2("/run/tinyhat/rw", MNT_DETACH);
	crashlog_setup();
	umount2("/run/tinyhat/boot", MNT_DETACH);
	if (!strcmp(where, "disk"))
		umount2("/run/tinyhat/data", MNT_DETACH);
	if (!strcmp(where, "file") && !exists("/run/tinyhat/persistroot")) {
		umount("/run/tinyhat/data");
		umount("/run/tinyhat/host");
		struct stat is;
		if (stat("/run/initramfs", &is) == 0)
			remove_all("/run/initramfs", is.st_dev);
	}
	snprintf(p, sizeof p, "%s\n", dev);
	write_file("/run/tinyhat/bootdev", p);
	if (!exists("/run/tinyhat/toram"))
		watch_boot_disk(medium);
	if (strcmp(init, SYSTEMD)) {
		printf("\033[?25h");
		fflush(stdout);
		say("quit");
		msleep(300);
	}
	switch_root(init);
	return 1;
}
