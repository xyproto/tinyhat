#define _GNU_SOURCE
#include <fcntl.h>
#include <fluidsynth.h>
#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SAMPLE_LEN 2048
#define SAMPLE_PERIOD 64
#define MEASURE_VOICES 32
#define MEASURE_CPU_SECONDS 0.1
#define MEASURE_MAX_FRAMES (4 * 44100)
#define BLOCK 64

static unsigned char *sf;
static size_t sf_len, sf_cap;

static void put(const void *p, size_t n)
{
	if (sf_len + n > sf_cap) {
		sf_cap = (sf_len + n) * 2;
		sf = realloc(sf, sf_cap);
		if (!sf) {
			perror("realloc");
			exit(1);
		}
	}
	memcpy(sf + sf_len, p, n);
	sf_len += n;
}

static void put8(unsigned v)
{
	unsigned char b = v;
	put(&b, 1);
}

static void put16(unsigned v)
{
	put8(v & 0xff);
	put8(v >> 8);
}

static void put32(uint32_t v)
{
	put16(v & 0xffff);
	put16(v >> 16);
}

static void putname(const char *s, size_t n)
{
	char b[20] = {0};
	memcpy(b, s, strlen(s));
	put(b, n);
}

static size_t chunk_begin(const char *id)
{
	put(id, 4);
	put32(0);
	return sf_len;
}

static void chunk_end(size_t start)
{
	uint32_t n = sf_len - start;
	sf[start - 4] = n;
	sf[start - 3] = n >> 8;
	sf[start - 2] = n >> 16;
	sf[start - 1] = n >> 24;
}

static size_t list_begin(const char *id, const char *type)
{
	size_t start = chunk_begin(id);
	put(type, 4);
	return start;
}

static void build_soundfont(void)
{
	size_t riff = list_begin("RIFF", "sfbk");

	size_t info = list_begin("LIST", "INFO");
	size_t c = chunk_begin("ifil");
	put16(2);
	put16(1);
	chunk_end(c);
	c = chunk_begin("isng");
	put("EMU8000", 8);
	chunk_end(c);
	c = chunk_begin("INAM");
	put("bench", 6);
	chunk_end(c);
	chunk_end(info);

	size_t sdta = list_begin("LIST", "sdta");
	c = chunk_begin("smpl");
	for (int i = 0; i < SAMPLE_LEN; i++)
		put16((uint16_t)(int16_t)lrint(16000.0 * sin(2.0 * M_PI * i / SAMPLE_PERIOD)));
	for (int i = 0; i < 46; i++)
		put16(0);
	chunk_end(c);
	chunk_end(sdta);

	size_t pdta = list_begin("LIST", "pdta");

	c = chunk_begin("phdr");
	putname("bench", 20);
	put16(0);
	put16(0);
	put16(0);
	put32(0);
	put32(0);
	put32(0);
	putname("EOP", 20);
	put16(0);
	put16(0);
	put16(1);
	put32(0);
	put32(0);
	put32(0);
	chunk_end(c);

	c = chunk_begin("pbag");
	put16(0);
	put16(0);
	put16(1);
	put16(0);
	chunk_end(c);

	c = chunk_begin("pmod");
	for (int i = 0; i < 10; i++)
		put8(0);
	chunk_end(c);

	c = chunk_begin("pgen");
	put16(41);
	put16(0);
	put16(0);
	put16(0);
	chunk_end(c);

	c = chunk_begin("inst");
	putname("sine", 20);
	put16(0);
	putname("EOI", 20);
	put16(1);
	chunk_end(c);

	c = chunk_begin("ibag");
	put16(0);
	put16(0);
	put16(4);
	put16(0);
	chunk_end(c);

	c = chunk_begin("imod");
	for (int i = 0; i < 10; i++)
		put8(0);
	chunk_end(c);

	c = chunk_begin("igen");
	put16(8);
	put16(9000);
	put16(9);
	put16(100);
	put16(54);
	put16(1);
	put16(53);
	put16(0);
	put16(0);
	put16(0);
	chunk_end(c);

	c = chunk_begin("shdr");
	putname("sine", 20);
	put32(0);
	put32(SAMPLE_LEN);
	put32(SAMPLE_PERIOD);
	put32(SAMPLE_LEN - SAMPLE_PERIOD);
	put32(44100);
	put8(60);
	put8(0);
	put16(0);
	put16(1);
	putname("EOS", 20);
	for (int i = 0; i < 26; i++)
		put8(0);
	chunk_end(c);

	chunk_end(pdta);
	chunk_end(riff);
}

static void *mem_open(const char *filename)
{
	if (strcmp(filename, "bench.sf2") != 0)
		return NULL;
	return calloc(1, sizeof(size_t));
}

static int mem_read(void *buf, fluid_long_long_t count, void *handle)
{
	size_t *pos = handle;
	if (count < 0 || *pos + (size_t)count > sf_len)
		return FLUID_FAILED;
	memcpy(buf, sf + *pos, count);
	*pos += count;
	return FLUID_OK;
}

static int mem_seek(void *handle, fluid_long_long_t offset, int origin)
{
	size_t *pos = handle;
	fluid_long_long_t base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? (fluid_long_long_t)*pos : (fluid_long_long_t)sf_len;
	if (base + offset < 0 || base + offset > (fluid_long_long_t)sf_len)
		return FLUID_FAILED;
	*pos = base + offset;
	return FLUID_OK;
}

static fluid_long_long_t mem_tell(void *handle)
{
	return *(size_t *)handle;
}

static int mem_close(void *handle)
{
	free(handle);
	return FLUID_OK;
}

static double cpu_seconds(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void quiet_log(int level, const char *message, void *data)
{
	(void)level;
	(void)message;
	(void)data;
}

static double measure(void)
{
	for (int l = FLUID_PANIC; l <= FLUID_DBG; l++)
		fluid_set_log_function(l, quiet_log, NULL);

	fluid_settings_t *settings = new_fluid_settings();
	fluid_settings_setnum(settings, "synth.sample-rate", 44100.0);
	fluid_settings_setint(settings, "synth.polyphony", MEASURE_VOICES);
	fluid_settings_setint(settings, "synth.reverb.active", 0);
	fluid_settings_setint(settings, "synth.chorus.active", 0);
	fluid_settings_setint(settings, "synth.cpu-cores", 1);
	fluid_settings_setint(settings, "synth.lock-memory", 0);
	fluid_synth_t *synth = new_fluid_synth(settings);
	if (!synth)
		return 0;

	fluid_sfloader_t *loader = new_fluid_defsfloader(settings);
	fluid_sfloader_set_callbacks(loader, mem_open, mem_read, mem_seek, mem_tell, mem_close);
	fluid_synth_add_sfloader(synth, loader);
	if (fluid_synth_sfload(synth, "bench.sf2", 1) == FLUID_FAILED) {
		delete_fluid_synth(synth);
		delete_fluid_settings(settings);
		return 0;
	}

	for (int ch = 0; ch < 16; ch++)
		fluid_synth_program_select(synth, ch, 1, 0, 0);
	for (int i = 0; i < MEASURE_VOICES; i++) {
		int ch = i % 15;
		if (ch >= 9)
			ch++;
		fluid_synth_noteon(synth, ch, 40 + i, 100);
	}

	float left[BLOCK], right[BLOCK];
	for (int i = 0; i < 16; i++)
		fluid_synth_write_float(synth, BLOCK, left, 0, 1, right, 0, 1);

	long frames = 0;
	double start = cpu_seconds(), elapsed = 0;
	while (elapsed < MEASURE_CPU_SECONDS && frames < MEASURE_MAX_FRAMES) {
		fluid_synth_write_float(synth, BLOCK, left, 0, 1, right, 0, 1);
		frames += BLOCK;
		elapsed = cpu_seconds() - start;
	}
	int active = fluid_synth_get_active_voice_count(synth);

	delete_fluid_synth(synth);
	delete_fluid_settings(settings);
	if (elapsed <= 0 || active < MEASURE_VOICES)
		return 0;
	return (double)active * frames / elapsed;
}

#define CACHE "/var/lib/tinyhat/bench.cache"
#define PIPEWIRE_CONF "/etc/pipewire/pipewire.conf.d/60-tinyhat-bench.conf"

static void cpuinfo_key(char *out, size_t n)
{
	static const char *const keys[] = {"model name", "Hardware", "Model", "CPU implementer", "CPU part"};
	char line[512];
	FILE *f = fopen("/proc/cpuinfo", "r");
	size_t len = 0;

	out[0] = '\0';
	if (f) {
		int seen[sizeof keys / sizeof *keys] = {0};
		while (fgets(line, sizeof line, f)) {
			for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
				size_t kl = strlen(keys[i]);
				char *colon;
				if (seen[i] || strncmp(line, keys[i], kl) != 0 || !(colon = strchr(line, ':')))
					continue;
				seen[i] = 1;
				colon += strspn(colon + 1, " \t") + 1;
				colon[strcspn(colon, "\n")] = '\0';
				len += snprintf(out + len, len < n ? n - len : 0, "%s;", colon);
			}
		}
		fclose(f);
	}
	if (len < n)
		snprintf(out + len, n - len, "cores=%ld", sysconf(_SC_NPROCESSORS_ONLN));
	for (char *c = out; *c; c++)
		if (*c == '\n' || *c == '=')
			*c = '_';
}

static long meminfo_mb(void)
{
	char line[256];
	long kb = 0;
	FILE *f = fopen("/proc/meminfo", "r");

	if (!f)
		return 0;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "MemTotal: %ld kB", &kb) == 1)
			break;
	fclose(f);
	return kb / 1024;
}

static int boot_device(char *dev, size_t n, char *key, size_t kn)
{
	char path[512], buf[256] = "";
	FILE *f = fopen("/run/tinyhat/bootdev", "r");
	const char *name;
	unsigned long long sectors = 0;

	if (!f)
		return 0;
	if (!fgets(dev, n, f))
		dev[0] = '\0';
	fclose(f);
	dev[strcspn(dev, "\n")] = '\0';
	if (!dev[0])
		return 0;
	name = strrchr(dev, '/') ? strrchr(dev, '/') + 1 : dev;
	snprintf(path, sizeof path, "/sys/class/block/%s/size", name);
	if ((f = fopen(path, "r"))) {
		if (fscanf(f, "%llu", &sectors) != 1)
			sectors = 0;
		fclose(f);
	}
	snprintf(path, sizeof path, "/sys/class/block/%s/../device/model", name);
	if ((f = fopen(path, "r"))) {
		if (!fgets(buf, sizeof buf, f))
			buf[0] = '\0';
		fclose(f);
	}
	buf[strcspn(buf, "\n")] = '\0';
	snprintf(key, kn, "%s;%llu", buf, sectors);
	for (char *c = key; *c; c++)
		if (*c == '=')
			*c = '_';
	return 1;
}

static double disk_mbps(const char *dev)
{
	const size_t chunk = 1 << 20;
	const int chunks = 8;
	struct timespec a, b;
	void *buf;
	double secs;
	int fd = open(dev, O_RDONLY | O_DIRECT | O_CLOEXEC);

	if (fd < 0)
		return 0;
	if (posix_memalign(&buf, 4096, chunk) != 0) {
		close(fd);
		return 0;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int i = 0; i < chunks; i++)
		if (pread(fd, buf, chunk, (off_t)i * chunk) != (ssize_t)chunk) {
			free(buf);
			close(fd);
			return 0;
		}
	clock_gettime(CLOCK_MONOTONIC, &b);
	free(buf);
	close(fd);
	secs = (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
	return secs > 0 ? chunks / secs : 0;
}

static int cache_field(const char *name, char *value, size_t n)
{
	char line[1024];
	size_t nl = strlen(name);
	int found = 0;
	FILE *f = fopen(CACHE, "r");

	if (!f)
		return 0;
	while (!found && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = '\0';
		if (!strncmp(line, name, nl) && line[nl] == '=') {
			snprintf(value, n, "%s", line + nl + 1);
			found = 1;
		}
	}
	fclose(f);
	return found;
}

static int cache_get(const char *key, const char *want, char *value, size_t n)
{
	char stored[1024], name[64];

	if (!cache_field(key, stored, sizeof stored) || strcmp(stored, want) != 0)
		return 0;
	snprintf(name, sizeof name, "%s_value", key);
	return cache_field(name, value, n);
}

static int write_file(const char *path, const char *text)
{
	char tmp[512];
	FILE *f;

	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return -1;
	fputs(text, f);
	if (fclose(f) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	char cpukey[512], devpath[256] = "", diskkey[384] = "", value[64], path[512], text[1024];
	double capacity = 0, mbps = 0;
	int have_disk;

	if (argc != 2) {
		fprintf(stderr, "usage: %s OUTPUT_DIRECTORY\n", argv[0]);
		return 2;
	}
	cpuinfo_key(cpukey, sizeof cpukey);
	have_disk = boot_device(devpath, sizeof devpath, diskkey, sizeof diskkey);
	if (cache_get("cpu", cpukey, value, sizeof value))
		capacity = atof(value);
	if (have_disk && cache_get("disk", diskkey, value, sizeof value))
		mbps = atof(value);
	int measured_cpu = capacity <= 0, measured_disk = have_disk && mbps <= 0;
	if (measured_cpu) {
		build_soundfont();
		capacity = measure();
		if (capacity <= 0) {
			fprintf(stderr, "%s: the FluidSynth benchmark failed\n", argv[0]);
			return 1;
		}
	}
	if (measured_disk)
		mbps = disk_mbps(devpath);
	if (measured_cpu || measured_disk) {
		mkdir("/var/lib/tinyhat", 0755);
		snprintf(text, sizeof text, "cpu=%s\ncpu_value=%.0f\n", cpukey, capacity);
		if (have_disk && mbps > 0)
			snprintf(text + strlen(text), sizeof text - strlen(text), "disk=%s\ndisk_value=%.1f\n", diskkey, mbps);
		write_file(CACHE, text);
	}

	long cores = sysconf(_SC_NPROCESSORS_ONLN);
	double budget = capacity * (cores > 1 ? 0.5 : 0.2);
	static const int rates[] = {44100, 32000, 22050};
	static const int polys[] = {32, 24, 18, 16, 12, 10, 8, 6, 4};
	int rate = 22050, poly = 4, found = 0;
	for (size_t i = 0; i < sizeof rates / sizeof *rates && !found; i++) {
		if ((double)rates[i] * polys[0] <= budget) {
			rate = rates[i];
			poly = polys[0];
			found = 1;
		}
	}
	for (size_t i = 1; i < sizeof polys / sizeof *polys && !found; i++) {
		if ((double)rate * polys[i] <= budget) {
			poly = polys[i];
			found = 1;
		}
	}
	int slow = rate < 44100 || poly < 32;
	long mem = meminfo_mb();

	snprintf(path, sizeof path, "%s/dosbox-x.conf", argv[1]);
	snprintf(text, sizeof text, "[mixer]\nrate=%d\nblocksize=%d\n\n[midi]\nfluid.samplerate=%d\nfluid.polyphony=%d\n",
		rate, rate < 44100 ? 1024 : 2048, rate, poly);
	if (write_file(path, text) != 0) {
		perror(path);
		return 1;
	}
	snprintf(path, sizeof path, "%s/bench.conf", argv[1]);
	double power = capacity * (double)(cores < 1 ? 1 : cores > 16 ? 16 : cores);
	const char *render_scale = power < 20e6 ? "0.5" : power < 60e6 ? "0.75" : "1";
	snprintf(text, sizeof text, "capacity=%.0f\ncores=%ld\nrate=%d\npolyphony=%d\nslow=%d\nmem_mb=%ld\ndisk_mbps=%.1f\nquantum=%d\nrender_scale=%s\n",
		capacity, cores, rate, poly, slow, mem, mbps, slow ? 2048 : 1024, render_scale);
	if (write_file(path, text) != 0) {
		perror(path);
		return 1;
	}
	if (slow) {
		mkdir("/etc/pipewire", 0755);
		mkdir("/etc/pipewire/pipewire.conf.d", 0755);
		write_file(PIPEWIRE_CONF, "context.properties = {\n    default.clock.quantum = 2048\n    default.clock.min-quantum = 1024\n}\n");
	} else if (unlink(PIPEWIRE_CONF) != 0 && errno != ENOENT) {
		perror(PIPEWIRE_CONF);
	}
	printf("capacity %.0f voice-samples/s%s, %ld cores: %d Hz, %d voices, %ld MiB RAM, disk %.1f MiB/s%s\n", capacity,
		measured_cpu ? "" : " (cached)", cores, rate, poly, mem, mbps, measured_disk || !have_disk ? "" : " (cached)");
	return 0;
}
