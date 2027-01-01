#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include <sound/asound_fm.h>
#include <unistd.h>

#include "speaker.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>

enum { RATE = 11025, SIZE = 512, HOP = 256, VOICES = 9, QUIET = 40, LOWEST = 90, HIGHEST = 5000, PAUSE = 40 };

typedef struct {
	int hz, power;
} Tone;

static struct pw_main_loop *loop;
static struct pw_stream *stream;
static int speaker = -1, fm = -1, filled, quiet_frames;
static bool use_fm, tracing, muted, silent;
static char device[64], offer[256];
static Tone voices[VOICES];
static int16_t history[SIZE], window[SIZE], wave[SIZE];

static int open_speaker(void)
{
	glob_t g;
	int fd = -1;
	if (glob("/dev/input/event*", 0, nullptr, &g))
		return -1;
	for (size_t i = 0; i < g.gl_pathc && fd < 0; i++) {
		char name[64] = "";
		fd = open(g.gl_pathv[i], O_RDWR | O_CLOEXEC);
		if (fd >= 0 && (ioctl(fd, EVIOCGNAME(sizeof name), name) < 0 || strcmp(name, "PC Speaker"))) {
			close(fd);
			fd = -1;
		}
		if (fd >= 0)
			snprintf(device, sizeof device, "%s", g.gl_pathv[i]);
	}
	globfree(&g);
	return fd;
}

static void hush(void)
{
	if (!tinyhat_speaker_write(speaker, 0))
		pw_log_warn("could not use the PC speaker: %s", strerror(errno));
}

static void lend(void)
{
	if (!*device || !*offer)
		return;
	unlink(offer);
	if (muted || silent)
		hush();
	else if (symlink(device, offer))
		pw_log_warn("could not offer the PC speaker to programs: %s", strerror(errno));
}

static int open_fm(void)
{
	glob_t g;
	int fd = -1;
	if (glob("/dev/snd/hwC*D*", 0, nullptr, &g))
		return -1;
	for (size_t i = 0; i < g.gl_pathc && fd < 0; i++) {
		struct snd_hwdep_info info = { 0 };
		fd = open(g.gl_pathv[i], O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd >= 0 && (ioctl(fd, SNDRV_HWDEP_IOCTL_INFO, &info) < 0 || info.iface < SNDRV_HWDEP_IFACE_OPL2 || info.iface > SNDRV_HWDEP_IFACE_OPL4)) {
			close(fd);
			fd = -1;
		}
	}
	globfree(&g);
	if (fd >= 0)
		ioctl(fd, SNDRV_DM_FM_IOCTL_RESET);
	return fd;
}

static void close_fm(void)
{
	if (fm >= 0)
		close(fm);
	fm = -1;
	memset(voices, 0, sizeof voices);
}

static int loudness(int power)
{
	int octave = 31 - __builtin_clz((unsigned)SPA_MAX(power, 1));
	return SPA_CLAMP(8 * octave + (power << 3 >> octave) - 49, 0, 63);
}

static void set_note(int v, int hz, bool on)
{
	int octave = 0;
	int64_t number = ((int64_t)hz << 20) / 49716;
	while (number > 1023) {
		number >>= 1;
		octave++;
	}
	ioctl(fm, SNDRV_DM_FM_IOCTL_PLAY_NOTE, &(struct snd_dm_fm_note){ .voice = v, .octave = octave, .fnum = number, .key_on = on });
}

static void set_voice(int v, Tone t)
{
	if (!voices[v].power || loudness(t.power) != loudness(voices[v].power))
		ioctl(fm, SNDRV_DM_FM_IOCTL_SET_VOICE, &(struct snd_dm_fm_voice){ .op = 1, .voice = v, .do_sustain = 1, .harmonic = 1,
			.volume = loudness(t.power), .attack = 15, .release = 9, .left = 1, .right = 1 });
	if (!voices[v].power || t.hz != voices[v].hz)
		set_note(v, t.hz, true);
	voices[v] = t;
}

static void stop_voice(int v)
{
	if (voices[v].power)
		set_note(v, voices[v].hz, false);
	voices[v] = (Tone){ 0 };
}

static void play_fm(const Tone *tones, int n)
{
	bool used[VOICES] = { false }, placed[VOICES] = { false };
	if (!n && (fm < 0 || ++quiet_frames > PAUSE)) {
		close_fm();
		return;
	}
	if (n)
		quiet_frames = 0;
	if (fm < 0 && (fm = open_fm()) < 0)
		return;
	for (int i = 0; i < n; i++) {
		int best = -1, near = tones[i].hz / 16 + RATE / SIZE / 2;
		for (int v = 0; v < VOICES; v++) {
			int away = abs(voices[v].hz - tones[i].hz);
			if (!used[v] && voices[v].power && away < near) {
				near = away;
				best = v;
			}
		}
		if (best < 0)
			continue;
		used[best] = placed[i] = true;
		set_voice(best, tones[i]);
	}
	for (int v = 0; v < VOICES; v++)
		if (!used[v])
			stop_voice(v);
	for (int i = 0, v = 0; i < n; i++) {
		if (placed[i])
			continue;
		while (used[v])
			v++;
		used[v] = true;
		set_voice(v, tones[i]);
	}
}

static void prepare(void)
{
	for (int i = 0; i < SIZE; i++) {
		window[i] = (int16_t)lrint(16383 * (0.5 - 0.5 * cos(2 * M_PI * i / SIZE)));
		wave[i] = (int16_t)lrint(16383 * sin(2 * M_PI * i / SIZE));
	}
}

static void transform(int32_t *re, int32_t *im)
{
	for (int i = 1, j = 0; i < SIZE; i++) {
		int bit = SIZE >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			int32_t t = re[i];
			re[i] = re[j];
			re[j] = t;
		}
	}
	for (int half = 1, step = SIZE / 2; half < SIZE; half *= 2, step /= 2)
		for (int k = 0; k < half; k++) {
			int32_t c = wave[(k * step + SIZE / 4) & (SIZE - 1)], s = -wave[k * step];
			for (int i = k; i < SIZE; i += half * 2) {
				int32_t *a = re + i, *b = im + i;
				int32_t x = (a[half] * c - b[half] * s) >> 14, y = (a[half] * s + b[half] * c) >> 14;
				a[half] = (*a - x) >> 1;
				b[half] = (*b - y) >> 1;
				*a = (*a + x) >> 1;
				*b = (*b + y) >> 1;
			}
		}
}

static int length(int32_t x, int32_t y)
{
	x = abs(x);
	y = abs(y);
	return x > y ? x + y * 3 / 8 : y + x * 3 / 8;
}

static int find_tones(Tone *tones, int limit)
{
	static int32_t re[SIZE], im[SIZE];
	static int power[SIZE / 2];
	int n = 0, first = LOWEST * SIZE / RATE, last = HIGHEST * SIZE / RATE;
	for (int i = 0; i < SIZE; i++) {
		re[i] = history[i] * window[i] >> 14;
		im[i] = 0;
	}
	transform(re, im);
	for (int i = first - 1; i <= last + 1; i++)
		power[i] = length(re[i], im[i]);
	for (int i = first; i <= last; i++) {
		int here = power[i], left = power[i - 1], right = power[i + 1], under = here * 2 - left - right;
		if (here < left || here <= right || under <= 0)
			continue;
		Tone t = { (i * 256 + (right - left) * 128 / under) * RATE / SIZE / 256, here };
		int at = n;
		while (at && tones[at - 1].power < here)
			at--;
		if (at == limit)
			continue;
		n = n < limit ? n + 1 : n;
		memmove(tones + at + 1, tones + at, (n - at - 1) * sizeof *tones);
		tones[at] = t;
	}
	int kept = 0;
	for (int i = 0; i < n; i++) {
		if (tones[i].power * 40 > tones[0].power && tones[i].power > 3)
			tones[kept++] = tones[i];
	}
	return kept;
}

static void listen(void)
{
	Tone tones[VOICES];
	int loud = 0;
	for (int i = SIZE - HOP; i < SIZE; i++)
		loud = abs(history[i]) > loud ? abs(history[i]) : loud;
	int n = loud < QUIET ? 0 : find_tones(tones, VOICES);
	if (tracing)
		for (int i = 0; i < n; i++)
			printf("%d:%d%c", tones[i].hz, loudness(tones[i].power), i < n - 1 ? ' ' : '\t');
	else
		play_fm(tones, n);
}

static void feed(const int16_t *samples, uint32_t n)
{
	while (n--) {
		history[SIZE - HOP + filled++] = *samples++;
		if (filled == HOP) {
			listen();
			memmove(history, history + HOP, (SIZE - HOP) * sizeof *history);
			filled = 0;
		}
	}
}

static void on_process(void *data)
{
	struct pw_buffer *b = pw_stream_dequeue_buffer(stream);
	(void)data;
	if (!b)
		return;
	struct spa_data *d = b->buffer->datas;
	if (use_fm && d->data) {
		uint32_t at = SPA_MIN(d->chunk->offset, d->maxsize), size = SPA_MIN(d->chunk->size, d->maxsize - at);
		feed(SPA_PTROFF(d->data, at, int16_t), size / sizeof(int16_t));
	}
	pw_stream_queue_buffer(stream, b);
}

static int watch(void)
{
	int player = tinyhat_speaker_file("tinyhat-speaker.lock", O_RDWR | O_CREAT);
	int only = tinyhat_speaker_file("tinyhat-speaker.watch", O_RDWR | O_CREAT);
	speaker = open_speaker();
	if (speaker < 0 || player < 0 || only < 0 || flock(only, LOCK_EX | LOCK_NB))
		return 1;
	for (;; sleep(1)) {
		unsigned long sounds = 0;
		if (ioctl(speaker, EVIOCGSND(sizeof sounds), &sounds) < 0)
			return 1;
		if (!(sounds >> SND_TONE & 1) || !tinyhat_speaker_free(speaker) || flock(player, LOCK_EX | LOCK_NB))
			continue;
		hush();
		flock(player, LOCK_UN);
	}
}

static void silence(void)
{
	if (use_fm)
		close_fm();
}

static void on_control(void *data, uint32_t id, const struct pw_stream_control *control)
{
	(void)data;
	if (id == SPA_PROP_mute && control->n_values)
		muted = control->values[0] > 0;
	else if (id == SPA_PROP_channelVolumes && control->n_values) {
		silent = true;
		for (uint32_t i = 0; i < control->n_values; i++)
			silent = silent && control->values[i] <= 0;
	} else
		return;
	lend();
}

static void on_state(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
	(void)data, (void)old, (void)error;
	if (state != PW_STREAM_STATE_STREAMING)
		silence();
	if (state == PW_STREAM_STATE_ERROR || (state == PW_STREAM_STATE_UNCONNECTED && old != PW_STREAM_STATE_UNCONNECTED))
		pw_main_loop_quit(loop);
}

static const struct pw_stream_events events = {
	PW_VERSION_STREAM_EVENTS,
	.process = on_process,
	.state_changed = on_state,
	.control_info = on_control,
};

static void on_signal(void *data, int number)
{
	(void)data, (void)number;
	pw_main_loop_quit(loop);
}

static int trace(void)
{
	int16_t samples[HOP];
	while (fread(samples, sizeof *samples, HOP, stdin) == HOP) {
		feed(samples, HOP);
		putchar('\n');
	}
	return 0;
}

int main(int argc, char **argv)
{
	uint8_t space[512];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(space, sizeof space);
	const struct spa_pod *params[1];
	if (argc > 1 && !strcmp(argv[1], "--watch"))
		return watch();
	prepare();
	use_fm = argc > 1 && !strcmp(argv[1], "--fm");
	if (argc > 1 && !strcmp(argv[argc - 1], "--trace")) {
		tracing = true;
		return trace();
	}
	if (!use_fm)
		speaker = open_speaker();
	if (!use_fm && speaker < 0) {
		fputs("tinyhat-speaker: no PC speaker was found\n", stderr);
		return 1;
	}
	unsetenv("PIPEWIRE_CONFIG_NAME");
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (dir)
		snprintf(offer, sizeof offer, "%s/tinyhat-speaker", dir);
	const char *name = use_fm ? "FM synth" : "PC speaker";
	pw_init(&argc, &argv);
	loop = pw_main_loop_new(nullptr);
	if (!loop)
		return 1;
	pw_loop_add_signal(pw_main_loop_get_loop(loop), SIGTERM, on_signal, nullptr);
	pw_loop_add_signal(pw_main_loop_get_loop(loop), SIGINT, on_signal, nullptr);
	stream = pw_stream_new_simple(pw_main_loop_get_loop(loop), name,
		pw_properties_new(PW_KEY_MEDIA_CLASS, "Audio/Sink", PW_KEY_NODE_NAME, use_fm ? "fm-synth" : "pc-speaker", PW_KEY_NODE_DESCRIPTION,
			name, PW_KEY_NODE_VIRTUAL, "false", PW_KEY_PRIORITY_SESSION, "100", PW_KEY_NODE_LATENCY, use_fm ? "256/11025" : "1024/11025", "resample.quality", "0", NULL),
		&events, nullptr);
	params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat,
		&SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_S16, .channels = 1, .rate = RATE, .position = { SPA_AUDIO_CHANNEL_MONO }));
	if (!stream || pw_stream_connect(stream, PW_DIRECTION_INPUT, PW_ID_ANY, PW_STREAM_FLAG_MAP_BUFFERS, params, 1) < 0) {
		fputs("tinyhat-speaker: PipeWire is not running\n", stderr);
		return 1;
	}
	lend();
	pw_main_loop_run(loop);
	silence();
	pw_stream_destroy(stream);
	pw_main_loop_destroy(loop);
	return 0;
}
