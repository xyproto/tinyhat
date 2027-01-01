#include <fluidsynth.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "speaker.h"

enum { SLOTS = 32, SLOT_MS = 25, LEAD = 4, CHORD = 4, REST = 40 };
enum { VOICES = 16, CHANNELS = 16, BLOCK = 64, FULL = 1 << 24, MAX_TRACKS = 64 };

typedef enum { PULSE, TRIANGLE, SAW, NOISE } Wave;

typedef struct {
	Wave wave;
	uint32_t duty;
	int loudness, decay_ms, sweep;
} Sound;

typedef struct {
	Sound sound;
	uint32_t phase, step, age;
	int level, decay, release, channel, key, velocity, noise, random;
	bool active, held;
} Voice;

typedef struct {
	int program, volume, expression, pan, bend, range, parameter;
	bool sustain;
	uint32_t bent;
} Channel;

struct _fluid_hashtable_t {
	double rate, gain;
};

struct _fluid_player_t {
	fluid_synth_t *synth;
	fluid_player_t *next;
	uint8_t *data;
	size_t size;
	struct {
		const uint8_t *at, *end;
		uint32_t due;
		int status;
	} tracks[MAX_TRACKS];
	int ntracks, division, tempo, loop, status;
	uint32_t tick;
	double left;
};

struct _fluid_synth_t {
	pthread_mutex_t lock;
	fluid_settings_t *settings;
	Voice voices[VOICES];
	Channel channels[CHANNELS];
	uint32_t steps[128], age;
	int rate, gain, spare;
	int32_t mix[BLOCK][2];
	int slot, turn;
	fluid_player_t *players;
};

static const Sound families[16] = {
	{ PULSE, 0x40000000, 90, 700, 0 }, { TRIANGLE, 0, 170, 350, 0 }, { PULSE, 0x80000000, 60, 0, 0 }, { PULSE, 0x30000000, 90, 450, 0 },
	{ TRIANGLE, 0, 220, 900, 0 }, { SAW, 0, 75, 0, 0 }, { SAW, 0, 70, 0, 0 }, { SAW, 0, 90, 0, 0 },
	{ PULSE, 0x40000000, 75, 0, 0 }, { TRIANGLE, 0, 170, 0, 0 }, { PULSE, 0x80000000, 70, 0, 0 }, { TRIANGLE, 0, 130, 0, 0 },
	{ PULSE, 0x20000000, 60, 1500, 0 }, { PULSE, 0x20000000, 90, 350, 0 }, { TRIANGLE, 0, 200, 150, 2 }, { NOISE, 0, 60, 800, 0 },
};

static int drum(int key, Sound *s)
{
	switch (key) {
	case 35: case 36: *s = (Sound){ TRIANGLE, 0, 256, 90, 5 }; return 45;
	case 37: case 39: *s = (Sound){ NOISE, 0, 110, 40, 0 }; return 108;
	case 38: case 40: *s = (Sound){ NOISE, 0, 120, 90, 0 }; return 112;
	case 42: case 44: case 54: case 69: case 70: *s = (Sound){ NOISE, 0, 50, 25, 0 }; return 127;
	case 46: *s = (Sound){ NOISE, 0, 50, 150, 0 }; return 127;
	case 49: case 52: case 55: case 57: *s = (Sound){ NOISE, 0, 70, 450, 0 }; return 120;
	case 51: case 53: case 59: *s = (Sound){ NOISE, 0, 35, 200, 0 }; return 127;
	case 41: case 43: case 45: case 47: case 48: case 50: *s = (Sound){ TRIANGLE, 0, 256, 140, 3 }; return key + 9;
	case 75: case 76: case 77: *s = (Sound){ PULSE, 0x80000000, 80, 30, 0 }; return key == 77 ? 79 : 84;
	default: *s = (Sound){ PULSE, 0x40000000, 70, 70, 0 }; return key + 12 > 127 ? 127 : key + 12;
	}
}

static int limit(int value, int low, int high)
{
	return value < low ? low : value > high ? high : value;
}

static int falloff(const fluid_synth_t *s, int ms)
{
	return ms ? limit(65536LL * 1000 * BLOCK / ((int64_t)s->rate * ms), 1, 65535) : 0;
}

static void bend(Channel *c)
{
	c->bent = (uint32_t)lrint(65536 * exp2((c->bend - 8192) * c->range / (8192.0 * 12)));
}

static void reset(fluid_synth_t *s)
{
	memset(s->voices, 0, sizeof s->voices);
	for (int i = 0; i < CHANNELS; i++)
		s->channels[i] = (Channel){ .volume = 100, .expression = 127, .pan = 64, .bend = 8192, .range = 2, .parameter = -1, .bent = 65536 };
}

static void let_go(Voice *v)
{
	if (v->channel != 9)
		v->decay = v->release > v->decay ? v->release : v->decay;
}

static void key_off(fluid_synth_t *s, int channel, int key)
{
	for (Voice *v = s->voices; v < s->voices + VOICES; v++)
		if (v->active && v->held && v->channel == channel && (key < 0 || v->key == key)) {
			v->held = false;
			if (!s->channels[channel].sustain)
				let_go(v);
		}
}

static void key_on(fluid_synth_t *s, int channel, int key, int velocity)
{
	Voice *best = s->voices;
	Channel *c = &s->channels[channel];
	for (Voice *v = s->voices; v < s->voices + VOICES; v++) {
		if (v->active && v->channel == channel && v->key == key) {
			best = v;
			break;
		}
		if (best->active && (!v->active || (best->held && !v->held) || (best->held == v->held && v->age < best->age)))
			best = v;
	}
	Sound sound = families[c->program >> 3];
	int pitch = channel == 9 ? drum(key, &sound) : key;
	*best = (Voice){ .sound = sound, .step = s->steps[pitch], .age = ++s->age, .level = FULL, .channel = channel, .key = key,
		.velocity = velocity, .noise = 1, .random = 0x1ace + key, .active = true, .held = true,
		.decay = falloff(s, sound.decay_ms), .release = falloff(s, 60) };
}

static void control(fluid_synth_t *s, int channel, int number, int value)
{
	Channel *c = &s->channels[channel];
	switch (number) {
	case 6:
		if (c->parameter == 0) {
			c->range = limit(value, 0, 24);
			bend(c);
		}
		break;
	case 7: c->volume = value; break;
	case 10: c->pan = value; break;
	case 11: c->expression = value; break;
	case 64:
		c->sustain = value >= 64;
		if (!c->sustain)
			for (Voice *v = s->voices; v < s->voices + VOICES; v++)
				if (v->active && !v->held && v->channel == channel)
					let_go(v);
		break;
	case 100: c->parameter = (c->parameter & 0x3f80) | value; break;
	case 101: c->parameter = (value << 7) | (c->parameter < 0 ? 0 : c->parameter & 127); break;
	case 98: case 99: c->parameter = -1; break;
	case 120:
		for (Voice *v = s->voices; v < s->voices + VOICES; v++)
			if (v->channel == channel)
				v->active = false;
		break;
	case 121:
		c->expression = 127;
		c->sustain = false;
		c->bend = 8192;
		bend(c);
		break;
	case 123: key_off(s, channel, -1); break;
	}
}

static uint32_t number(const uint8_t **at, const uint8_t *end)
{
	uint32_t n = 0;
	while (*at < end) {
		uint8_t b = *(*at)++;
		n = n << 7 | (b & 127);
		if (b < 128)
			break;
	}
	return n;
}

static bool rewind_song(fluid_player_t *p)
{
	const uint8_t *d = p->data, *end = d + p->size;
	if (p->size < 14 || memcmp(d, "MThd", 4))
		return false;
	p->division = d[12] << 8 | d[13];
	if (!p->division || p->division & 0x8000)
		p->division = 96;
	p->ntracks = 0;
	p->tempo = 500000;
	p->tick = 0;
	p->left = 0;
	for (d += 14; end - d >= 8 && p->ntracks < MAX_TRACKS;) {
		uint32_t size = (uint32_t)d[4] << 24 | d[5] << 16 | d[6] << 8 | d[7];
		bool track = !memcmp(d, "MTrk", 4);
		d += 8;
		if (size > (size_t)(end - d))
			size = end - d;
		if (track) {
			auto t = &p->tracks[p->ntracks++];
			t->at = d;
			t->end = d + size;
			t->status = 0;
			t->due = number(&t->at, t->end);
		}
		d += size;
	}
	return p->ntracks > 0;
}

static void event(fluid_player_t *p, int n)
{
	auto t = &p->tracks[n];
	fluid_synth_t *s = p->synth;
	int first = *t->at;
	if (first & 128)
		t->at++;
	else
		first = t->status;
	if (first == 0xff && t->at < t->end) {
		int type = *t->at++;
		uint32_t size = number(&t->at, t->end);
		if (size > (size_t)(t->end - t->at))
			size = t->end - t->at;
		if (type == 0x51 && size == 3)
			p->tempo = t->at[0] << 16 | t->at[1] << 8 | t->at[2];
		t->at = type == 0x2f ? t->end : t->at + size;
	} else if (first >= 0xf0) {
		uint32_t size = number(&t->at, t->end);
		t->at += size > (size_t)(t->end - t->at) ? (size_t)(t->end - t->at) : size;
	} else if (first >= 0x80) {
		int c = first & 15, a = t->at < t->end ? *t->at++ & 127 : 0, b = 0;
		t->status = first;
		if ((first & 0xe0) != 0xc0)
			b = t->at < t->end ? *t->at++ & 127 : 0;
		switch (first >> 4) {
		case 8: key_off(s, c, a); break;
		case 9: b ? key_on(s, c, a, b) : key_off(s, c, a); break;
		case 11: control(s, c, a, b); break;
		case 12: s->channels[c].program = a; break;
		case 14:
			s->channels[c].bend = b << 7 | a;
			bend(&s->channels[c]);
			break;
		}
	} else {
		t->at = t->end;
	}
	if (t->at < t->end)
		t->due += number(&t->at, t->end);
}

static void play(fluid_player_t *p)
{
	if (p->status != FLUID_PLAYER_PLAYING)
		return;
	p->left += BLOCK * 1e6 / p->synth->rate;
	for (;;) {
		uint32_t next = UINT32_MAX;
		for (int i = 0; i < p->ntracks; i++)
			if (p->tracks[i].at < p->tracks[i].end && p->tracks[i].due < next)
				next = p->tracks[i].due;
		if (next == UINT32_MAX) {
			for (int c = 0; c < CHANNELS; c++)
				key_off(p->synth, c, -1);
			bool again = p->tick && p->loop && rewind_song(p);
			if (!again)
				p->status = FLUID_PLAYER_DONE;
			else if (p->loop > 0)
				p->loop--;
			return;
		}
		double wait = (double)(next - p->tick) * p->tempo / p->division;
		if (wait > p->left)
			return;
		p->left -= wait;
		p->tick = next;
		for (int i = 0; i < p->ntracks; i++)
			while (p->tracks[i].at < p->tracks[i].end && p->tracks[i].due <= next)
				event(p, i);
	}
}

static void add_voice(fluid_synth_t *s, Voice *v)
{
	const Channel *c = &s->channels[v->channel];
	int peak = (v->level >> 12) * v->sound.loudness >> 8;
	peak = peak * v->velocity / 127 * c->volume / 127 * c->expression / 127 * s->gain * 3 >> 12;
	int left = peak * limit(128 - c->pan, 0, 64) >> 6, right = peak * limit(c->pan, 0, 64) >> 6;
	uint32_t phase = v->phase, step = (uint64_t)v->step * c->bent >> 16;
	switch (v->sound.wave) {
	case PULSE:
		for (int i = 0; i < BLOCK; i++, phase += step) {
			bool high = phase < v->sound.duty;
			s->mix[i][0] += high ? left : -left;
			s->mix[i][1] += high ? right : -right;
		}
		break;
	case NOISE:
		for (int i = 0; i < BLOCK; i++) {
			uint32_t before = phase;
			phase += step * 2;
			if (phase < before) {
				v->random = v->random >> 1 ^ (-(v->random & 1) & 0xb400);
				v->noise = v->random & 1 ? 1 : -1;
			}
			s->mix[i][0] += v->noise * left;
			s->mix[i][1] += v->noise * right;
		}
		break;
	default:
		for (int i = 0; i < BLOCK; i++, phase += step) {
			int x = (int)(phase >> 20) - 2048;
			if (v->sound.wave == TRIANGLE)
				x = 2 * abs(x) - 2048;
			s->mix[i][0] += x * left >> 11;
			s->mix[i][1] += x * right >> 11;
		}
	}
	v->phase = phase;
	v->step -= v->step / 256 * v->sound.sweep;
	v->level -= (int64_t)v->level * v->decay >> 16;
	if (v->level < FULL / 512)
		v->active = false;
}

static struct {
	pthread_mutex_t queue, output;
	pthread_cond_t filled;
	int notes[SLOTS], first, count, fd, lock;
	bool running, stopped;
} speaker = { .queue = PTHREAD_MUTEX_INITIALIZER, .output = PTHREAD_MUTEX_INITIALIZER, .filled = PTHREAD_COND_INITIALIZER, .fd = -1, .lock = -1 };

static void stop_notes(void)
{
	pthread_mutex_lock(&speaker.output);
	speaker.stopped = true;
	if (tinyhat_speaker_free(speaker.fd))
		tinyhat_speaker_write(speaker.fd, 0);
	pthread_mutex_unlock(&speaker.output);
}

static bool sound(int hz)
{
	int allowed = hz ? tinyhat_speaker_open() : -1;
	pthread_mutex_lock(&speaker.output);
	bool ok = !speaker.stopped && (!hz || allowed >= 0) && tinyhat_speaker_free(speaker.fd);
	if (ok) {
		if (speaker.lock >= 0)
			flock(speaker.lock, hz ? LOCK_SH : LOCK_UN);
		tinyhat_speaker_write(speaker.fd, hz);
	}
	pthread_mutex_unlock(&speaker.output);
	if (allowed >= 0)
		close(allowed);
	return ok;
}

static void *play_notes(void *)
{
	struct timespec next;
	int now = 0, rest = 0;
	for (;;) {
		pthread_mutex_lock(&speaker.queue);
		if (!speaker.count) {
			pthread_mutex_unlock(&speaker.queue);
			if (now)
				sound(0);
			now = 0;
			pthread_mutex_lock(&speaker.queue);
			while (speaker.count < LEAD)
				pthread_cond_wait(&speaker.filled, &speaker.queue);
			clock_gettime(CLOCK_MONOTONIC, &next);
		}
		int hz = speaker.notes[speaker.first];
		speaker.first = (speaker.first + 1) % SLOTS;
		speaker.count--;
		pthread_mutex_unlock(&speaker.queue);
		if (!tinyhat_speaker_free(speaker.fd)) {
			rest = REST;
			now = 0;
		} else if (rest)
			rest--;
		else if (hz != now) {
			sound(hz);
			now = hz;
		}
		next.tv_nsec += SLOT_MS * 1000000;
		if (next.tv_nsec >= 1000000000) {
			next.tv_nsec -= 1000000000;
			next.tv_sec++;
		}
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);
	}
	return nullptr;
}

static void send_note(int hz)
{
	pthread_mutex_lock(&speaker.queue);
	if (!speaker.running) {
		pthread_t thread;
		if (speaker.fd < 0)
			speaker.fd = tinyhat_speaker_open();
		if (speaker.fd >= 0 && speaker.lock < 0)
			speaker.lock = tinyhat_speaker_file("tinyhat-speaker.lock", O_RDWR | O_CREAT);
		if (speaker.fd >= 0 && !pthread_create(&thread, nullptr, play_notes, nullptr)) {
			pthread_detach(thread);
			atexit(stop_notes);
			speaker.running = true;
		}
	}
	if (speaker.running && (hz || speaker.count)) {
		if (speaker.count == SLOTS) {
			speaker.first = (speaker.first + 1) % SLOTS;
			speaker.count--;
		}
		speaker.notes[(speaker.first + speaker.count++) % SLOTS] = hz;
		pthread_cond_signal(&speaker.filled);
	}
	pthread_mutex_unlock(&speaker.queue);
}

static int next_note(fluid_synth_t *s)
{
	int loudest[CHORD] = { 0 }, notes[CHORD], n = 0;
	for (const Voice *v = s->voices; v < s->voices + VOICES; v++) {
		const Channel *c = &s->channels[v->channel];
		int loud = (v->level >> 12) * v->sound.loudness / 256 * v->velocity / 127 * c->volume / 127 * c->expression / 127;
		if (!v->active || loud < 64)
			continue;
		if (v->sound.wave == NOISE)
			loud /= 4;
		int at = n;
		while (at && loudest[at - 1] < loud)
			at--;
		if (at == CHORD)
			continue;
		n = n < CHORD ? n + 1 : n;
		memmove(loudest + at + 1, loudest + at, (n - at - 1) * sizeof *loudest);
		memmove(notes + at + 1, notes + at, (n - at - 1) * sizeof *notes);
		loudest[at] = loud;
		notes[at] = (int)(((uint64_t)v->step * c->bent >> 16) * s->rate >> 32);
	}
	while (n > 1 && loudest[n - 1] * 5 < loudest[0])
		n--;
	return n ? limit(notes[s->turn++ % n], 40, 8000) : 0;
}

static void next_block(fluid_synth_t *s)
{
	memset(s->mix, 0, sizeof s->mix);
	for (fluid_player_t *p = s->players; p; p = p->next)
		play(p);
	for (Voice *v = s->voices; v < s->voices + VOICES; v++)
		if (v->active)
			add_voice(s, v);
	s->spare = BLOCK;
	s->slot += BLOCK * 1000;
	if (s->slot >= SLOT_MS * s->rate) {
		s->slot -= SLOT_MS * s->rate;
		send_note(next_note(s));
	}
}

fluid_settings_t *new_fluid_settings(void)
{
	fluid_settings_t *s = malloc(sizeof *s);
	if (s)
		*s = (fluid_settings_t){ 44100, 0.2 };
	return s;
}

void delete_fluid_settings(fluid_settings_t *s)
{
	free(s);
}

int fluid_settings_setnum(fluid_settings_t *s, const char *name, double value)
{
	if (!strcmp(name, "synth.sample-rate"))
		s->rate = value;
	else if (!strcmp(name, "synth.gain"))
		s->gain = value;
	return FLUID_OK;
}

int fluid_settings_getnum(fluid_settings_t *s, const char *name, double *value)
{
	if (!strcmp(name, "synth.sample-rate"))
		*value = s->rate;
	else if (!strcmp(name, "synth.gain"))
		*value = s->gain;
	else
		return FLUID_FAILED;
	return FLUID_OK;
}

int fluid_settings_setint(fluid_settings_t *, const char *, int)
{
	return FLUID_OK;
}

int fluid_settings_setstr(fluid_settings_t *, const char *, const char *)
{
	return FLUID_OK;
}

void fluid_synth_set_gain(fluid_synth_t *s, float gain)
{
	s->gain = limit((int)(gain * 1024), 0, 4096);
}

float fluid_synth_get_gain(fluid_synth_t *s)
{
	return s->gain / 1024.0f;
}

fluid_synth_t *new_fluid_synth(fluid_settings_t *settings)
{
	fluid_synth_t *s = calloc(1, sizeof *s);
	if (!s)
		return nullptr;
	pthread_mutex_init(&s->lock, nullptr);
	s->settings = settings;
	s->rate = limit((int)settings->rate, 8000, 96000);
	fluid_synth_set_gain(s, settings->gain);
	for (int i = 0; i < 128; i++) {
		double hz = 440 * exp2((i - 69) / 12.0);
		s->steps[i] = (uint32_t)(fmin(hz / s->rate, 0.24) * 4294967296.0);
	}
	reset(s);
	return s;
}

void delete_fluid_synth(fluid_synth_t *s)
{
	if (s)
		pthread_mutex_destroy(&s->lock);
	free(s);
}

fluid_settings_t *fluid_synth_get_settings(fluid_synth_t *s)
{
	return s->settings;
}

int fluid_synth_sfload(fluid_synth_t *, const char *, int)
{
	return 1;
}

int fluid_synth_sfcount(fluid_synth_t *)
{
	return 1;
}

int fluid_is_soundfont(const char *)
{
	return 1;
}

int fluid_is_midifile(const char *name)
{
	char head[4] = "";
	FILE *f = fopen(name, "rbe");
	if (!f)
		return 0;
	bool midi = fread(head, 1, 4, f) == 4 && !memcmp(head, "MThd", 4);
	fclose(f);
	return midi;
}

#define LOCKED(good, action) \
	if (!s || !(good)) \
		return FLUID_FAILED; \
	pthread_mutex_lock(&s->lock); \
	action; \
	pthread_mutex_unlock(&s->lock); \
	return FLUID_OK
#define VALID(value, count) ((unsigned)(value) < (count))

int fluid_synth_noteon(fluid_synth_t *s, int channel, int key, int velocity)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(key, 128) && VALID(velocity, 128), velocity ? key_on(s, channel, key, velocity) : key_off(s, channel, key));
}

int fluid_synth_noteoff(fluid_synth_t *s, int channel, int key)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(key, 128), key_off(s, channel, key));
}

int fluid_synth_cc(fluid_synth_t *s, int channel, int number, int value)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(value, 128), control(s, channel, number, value));
}

int fluid_synth_program_change(fluid_synth_t *s, int channel, int program)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(program, 128), s->channels[channel].program = program);
}

int fluid_synth_program_select(fluid_synth_t *s, int channel, int, int, int program)
{
	return fluid_synth_program_change(s, channel, program);
}

int fluid_synth_pitch_bend(fluid_synth_t *s, int channel, int value)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(value, 16384), s->channels[channel].bend = value; bend(&s->channels[channel]));
}

int fluid_synth_pitch_wheel_sens(fluid_synth_t *s, int channel, int value)
{
	LOCKED(VALID(channel, CHANNELS) && VALID(value, 73), s->channels[channel].range = value; bend(&s->channels[channel]));
}

int fluid_synth_channel_pressure(fluid_synth_t *, int, int)
{
	return FLUID_OK;
}

int fluid_synth_key_pressure(fluid_synth_t *, int, int, int)
{
	return FLUID_OK;
}

int fluid_synth_all_notes_off(fluid_synth_t *s, int channel)
{
	LOCKED(channel < CHANNELS, for (int c = 0; c < CHANNELS; c++) if (channel < 0 || c == channel) key_off(s, c, -1));
}

int fluid_synth_all_sounds_off(fluid_synth_t *s, int channel)
{
	LOCKED(channel < CHANNELS, for (int c = 0; c < CHANNELS; c++) if (channel < 0 || c == channel) control(s, c, 120, 0));
}

int fluid_synth_system_reset(fluid_synth_t *s)
{
	LOCKED(true, reset(s));
}

int fluid_synth_sysex(fluid_synth_t *s, const char *data, int size, char *, int *, int *handled, int dry)
{
	bool known = size == 4 && data[0] == 0x7e && data[2] == 9;
	if (handled)
		*handled = known;
	return known && !dry ? fluid_synth_system_reset(s) : FLUID_OK;
}

#define WRITE(name, type, convert) \
	int name(fluid_synth_t *s, int n, void *l, int lat, int lstep, void *r, int rat, int rstep) \
	{ \
		type *left = (type *)l + lat, *right = (type *)r + rat; \
		LOCKED(l && r, for (; n > 0; n--, left += lstep, right += rstep) { \
			if (!s->spare) \
				next_block(s); \
			int32_t *m = s->mix[BLOCK - s->spare--]; \
			*left = convert(m[0]); \
			*right = convert(m[1]); \
		}); \
	}
#define TO_S16(x) limit((x) * 8, -32768, 32767)
#define TO_FLOAT(x) ((x) * (1 / 4096.0f))

WRITE(fluid_synth_write_s16, int16_t, TO_S16)
WRITE(fluid_synth_write_float, float, TO_FLOAT)

fluid_player_t *new_fluid_player(fluid_synth_t *s)
{
	fluid_player_t *p = calloc(1, sizeof *p);
	if (!p)
		return nullptr;
	p->synth = s;
	p->loop = 0;
	pthread_mutex_lock(&s->lock);
	p->next = s->players;
	s->players = p;
	pthread_mutex_unlock(&s->lock);
	return p;
}

void delete_fluid_player(fluid_player_t *p)
{
	if (!p)
		return;
	pthread_mutex_lock(&p->synth->lock);
	for (fluid_player_t **at = &p->synth->players; *at; at = &(*at)->next)
		if (*at == p) {
			*at = p->next;
			break;
		}
	pthread_mutex_unlock(&p->synth->lock);
	free(p->data);
	free(p);
}

int fluid_player_add_mem(fluid_player_t *p, const void *data, size_t size)
{
	uint8_t *copy = malloc(size ? size : 1);
	if (!copy)
		return FLUID_FAILED;
	memcpy(copy, data, size);
	fluid_synth_t *s = p->synth;
	bool fine = false;
	pthread_mutex_lock(&s->lock);
	free(p->data);
	p->data = copy;
	p->size = size;
	fine = rewind_song(p);
	pthread_mutex_unlock(&s->lock);
	return fine ? FLUID_OK : FLUID_FAILED;
}

int fluid_player_add(fluid_player_t *p, const char *name)
{
	FILE *f = fopen(name, "rbe");
	long size;
	int result = FLUID_FAILED;
	if (!f)
		return result;
	if (!fseek(f, 0, SEEK_END) && (size = ftell(f)) > 0 && size < 16 << 20) {
		uint8_t *data = malloc(size);
		rewind(f);
		if (data && fread(data, 1, size, f) == (size_t)size)
			result = fluid_player_add_mem(p, data, size);
		free(data);
	}
	fclose(f);
	return result;
}

int fluid_player_play(fluid_player_t *p)
{
	fluid_synth_t *s = p->synth;
	LOCKED(p->data, p->status = FLUID_PLAYER_PLAYING);
}

int fluid_player_stop(fluid_player_t *p)
{
	fluid_synth_t *s = p->synth;
	LOCKED(true, p->status = FLUID_PLAYER_DONE; for (int c = 0; c < CHANNELS; c++) key_off(s, c, -1));
}

int fluid_player_set_loop(fluid_player_t *p, int loop)
{
	fluid_synth_t *s = p->synth;
	LOCKED(true, p->loop = loop < 0 ? -1 : loop > 0 ? loop - 1 : 0);
}

int fluid_player_get_status(fluid_player_t *p)
{
	return p->status;
}

fluid_log_function_t fluid_set_log_function(int, fluid_log_function_t, void *)
{
	return nullptr;
}

void fluid_default_log_function(int, const char *, void *)
{
}

int fluid_audio_driver_register(const char **)
{
	return FLUID_OK;
}

void fluid_version(int *major, int *minor, int *micro)
{
	*major = FLUIDSYNTH_VERSION_MAJOR;
	*minor = FLUIDSYNTH_VERSION_MINOR;
	*micro = FLUIDSYNTH_VERSION_MICRO;
}

const char *fluid_version_str(void)
{
	return FLUIDSYNTH_VERSION;
}
