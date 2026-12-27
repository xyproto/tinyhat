#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HEADER = 129, INSTRUMENT = 63, LAYER = 47, SAMPLE = 96, GUARD = 4, TAPS = 16 };
enum { M_16BIT = 1, M_UNSIGNED = 2, M_LOOP = 4, M_PINGPONG = 8, M_REVERSE = 16 };

typedef struct {
	uint8_t head[SAMPLE];
	double *x;
	int n;
	double start, end;
	int rate, mode;
} Sample;

static uint32_t get(const uint8_t *p, int n)
{
	uint32_t v = 0;
	for (int i = 0; i < n; i++)
		v |= (uint32_t)p[i] << 8 * i;
	return v;
}

static void put(uint8_t *p, uint32_t v, int n)
{
	for (int i = 0; i < n; i++)
		p[i] = v >> 8 * i;
}

static double at(const Sample *s, double i)
{
	double loop = s->end - s->start;
	if (s->mode & M_LOOP && i >= s->end && loop >= 1) {
		if (s->mode & M_PINGPONG) {
			double k = fmod(i - s->end, 2 * loop);
			i = k < loop ? s->end - k : s->start + k - loop;
		} else {
			i = s->start + fmod(i - s->start, loop);
		}
	}
	int a = (int)floor(i);
	double f = i - a, p = a >= 0 && a < s->n ? s->x[a] : 0, q = a + 1 >= 0 && a + 1 < s->n ? s->x[a + 1] : 0;
	return f < 1e-9 ? p : p + (q - p) * f;
}

static double filtered(const Sample *s, double pos, double ratio)
{
	double cut = ratio * 0.95, half = TAPS / cut, sum = 0, weight = 0;
	for (int i = (int)ceil(pos - half); i <= (int)floor(pos + half); i++) {
		double t = (i - pos) * cut, w = 0.5 + 0.5 * cos(M_PI * (i - pos) / half);
		double k = w * (fabs(t) < 1e-9 ? 1 : sin(M_PI * t) / (M_PI * t));
		sum += k * at(s, i);
		weight += k;
	}
	return sum / weight;
}

static double ratio_for(const Sample *s, int rate, int *n)
{
	double ratio = rate < s->rate ? (double)rate / s->rate : 1, loop = s->end - s->start;
	bool looped = s->mode & M_LOOP && loop >= 1;
	if (looped && ratio < 1)
		ratio = fmax(1, round(loop * ratio)) / loop;
	*n = looped ? (int)ceil(s->end * ratio) + GUARD : (int)(s->n * ratio);
	if (ratio == 1 && *n > s->n)
		*n = s->n;
	return ratio;
}

static long size_for(const Sample *s, int count, int rate, bool narrow)
{
	long size = HEADER + INSTRUMENT + LAYER;
	for (int i = 0; i < count; i++) {
		int n;
		ratio_for(&s[i], rate, &n);
		size += SAMPLE + (long)n * (s[i].mode & M_16BIT && !narrow ? 2 : 1);
	}
	return size;
}

static void write_sample(FILE *f, const Sample *s, int rate, bool narrow)
{
	uint8_t head[SAMPLE];
	int n, mode = s->mode;
	double ratio = ratio_for(s, rate, &n), start = s->start * ratio, end = s->end * ratio;
	bool looped = s->mode & M_LOOP && s->end - s->start >= 1;

	if (narrow)
		mode &= ~M_16BIT;
	int width = mode & M_16BIT ? 2 : 1;
	memcpy(head, s->head, SAMPLE);
	head[7] = looped ? (int)((start - floor(start)) * 16) | (int)((end - floor(end)) * 16) << 4 : 0;
	put(head + 8, n * width, 4);
	put(head + 12, (int)start * width, 4);
	put(head + 16, (looped ? (int)end : n) * width, 4);
	put(head + 20, (uint32_t)lround(s->rate * ratio), 2);
	head[55] = mode;
	fwrite(head, 1, SAMPLE, f);
	for (int i = 0; i < n; i++) {
		double v = ratio < 1 ? filtered(s, i / ratio, ratio) : at(s, i);
		long q = lround(v * (width == 2 ? 32767 : 127)), top = width == 2 ? 32767 : 127;
		q = q > top ? top : q < -top - 1 ? -top - 1 : q;
		if (mode & M_UNSIGNED)
			q += top + 1;
		uint8_t b[2] = { q, q >> 8 };
		fwrite(b, 1, width, f);
	}
}

static void shrink(const uint8_t *d, const Sample *s, int count, const char *out, int rate, bool narrow)
{
	uint8_t head[HEADER + INSTRUMENT + LAYER];
	FILE *f = fopen(out, "wb");
	if (!f) {
		perror(out);
		exit(1);
	}
	memcpy(head, d, sizeof head);
	fwrite(head, 1, sizeof head, f);
	for (int i = 0; i < count; i++)
		write_sample(f, &s[i], rate, narrow);
	long size = ftell(f);
	put(head + 89, size - HEADER - INSTRUMENT - LAYER, 4);
	put(head + HEADER + 18, size - HEADER, 4);
	put(head + HEADER + INSTRUMENT + 2, size - HEADER - INSTRUMENT - LAYER, 4);
	rewind(f);
	fwrite(head, 1, sizeof head, f);
	if (ferror(f) || fclose(f)) {
		perror(out);
		exit(1);
	}
}

int main(int argc, char *argv[])
{
	static const struct { int rate; bool narrow; } steps[] = { { 22050, false }, { 16000, false }, { 22050, true }, { 16000, true }, { 11025, true } };
	if (argc != 4) {
		fprintf(stderr, "Usage: patshrink IN.PAT OUT.PAT MAXBYTES\n");
		return 2;
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	long size = ftell(f), max = atol(argv[3]), o = HEADER + INSTRUMENT + LAYER;
	rewind(f);
	uint8_t *d = malloc(size + 1);
	if (!d || fread(d, 1, size, f) != (size_t)size || size < o || memcmp(d, "GF1PATCH1", 9) || d[HEADER + 22] != 1) {
		fprintf(stderr, "patshrink: %s is not a GF1 patch with one layer\n", argv[1]);
		return 1;
	}
	fclose(f);
	int count = d[HEADER + INSTRUMENT + 6];
	Sample *s = calloc(count, sizeof *s);
	for (int i = 0; i < count; i++) {
		if (o + SAMPLE > size || o + SAMPLE + (long)get(d + o + 8, 4) > size) {
			fprintf(stderr, "patshrink: %s is cut short\n", argv[1]);
			return 1;
		}
		Sample *t = &s[i];
		memcpy(t->head, d + o, SAMPLE);
		t->mode = d[o + 55];
		int width = t->mode & M_16BIT ? 2 : 1;
		t->n = get(d + o + 8, 4) / width;
		t->start = get(d + o + 12, 4) / width + (d[o + 7] & 15) / 16.0;
		t->end = get(d + o + 16, 4) / width + (d[o + 7] >> 4) / 16.0;
		t->rate = get(d + o + 20, 2);
		if (t->end > t->n)
			t->end = t->n;
		t->x = malloc((t->n + 1) * sizeof *t->x);
		for (int j = 0; j < t->n; j++) {
			int v = get(d + o + SAMPLE + (long)j * width, width);
			if (t->mode & M_UNSIGNED)
				v -= width == 2 ? 32768 : 128;
			else
				v = width == 2 ? (int16_t)v : (int8_t)v;
			t->x[j] = v / (width == 2 ? 32767.0 : 127.0);
		}
		o += SAMPLE + get(d + o + 8, 4);
	}
	size_t step = 0;
	while (step + 1 < sizeof steps / sizeof *steps && size_for(s, count, steps[step].rate, steps[step].narrow) > max)
		step++;
	shrink(d, s, count, argv[2], steps[step].rate, steps[step].narrow);
	for (int i = 0; i < count; i++)
		free(s[i].x);
	free(s);
	free(d);
	return 0;
}
