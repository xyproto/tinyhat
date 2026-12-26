#include "songs.h"
#include <math.h>
#include <string.h>

#define VOICES 4
#define PATTERNS 10
#define ROWS 64
#define TEMPO 104
#define CUT 1
#define COUNT(a) (sizeof(a) / sizeof *(a))

static const char* const score[VOICES][PATTERNS] = {
    {
        "a...b...a...g..-f.e.g.e.f.e.g..-a...b...a...g..-a.e.b.e.a.e.b..-",
        "g.f.a.f.b.f.a.f.g.f.a.f.b.f.a..-g-g-g.-.........a-a-g..-a-a-g..-",
        "a...b...a...g..-f.e.g.e.f.e.g..-a...b...a...g..-a.e.b.e.a.e.b..-",
        "g.f.a.f.b.f.a.f.g.f.a.f.b.f.a..-..........e.f.g.a.a-............",
        "b-b-b.-.a-a-a.-.g-g-g.-.g-g-g.-.g...f.a.e.g.f.a.e..-............",
        "b-b-b.-.a-a-a.-.g-g-g.-.g-g-g.-.e.b.f.b.g.b.a.b.g.b.g.e.-.......",
        "a...b...a...g..-f.e.g.e.f.e.g..-a...b...a...g..-a.e.b.e.a.e.b..-",
        "g.f.a.f.b.f.a.f.g.f.a.f.b.f.a..-g-g-g.-.........a-a-g..-a-a-g..-",
        "a...b...a...g..-f.e.g.e.f.e.g..-a...b...a...g..-a.e.b.e.a.e.b..-",
        "g.f.a.f.b.f.a.f.g.f.a.f.b.f.a..-..........e.f.g.a.a-............",
    },
    {
        "................................................................",
        "................................e-e-e.-.............e..-....e..-",
        "................................................................",
        "................................................f.f-............",
        "e-e-e.-.e-e-e.-.e-e-e.-.e-e-e.-.................................",
        "e-e-e.-.e-e-e.-.e-e-e.-.e-e-e.-.................................",
        "................................................................",
        "................................e-e-e.-.............e..-....e..-",
        "................................................................",
        "................................................f.f-............",
    },
    {
        "A.d.B.d.A.d.G..-A.d.c.B.A.d.c..-A.d.B.d.A.d.G..-d.c.B.c.d.c.B..-",
        "G...A...B...A...G...A...B...A..-c-c-c-B-A-B-G.-.A-A-B-c-A-A-B-c-",
        "A.d.B.d.A.d.G..-A.d.c.B.A.d.c..-A.d.B.d.A.d.G..-d.c.B.c.d.c.B..-",
        "G...A...B...A...G...A...B...A..-G.A.B.c.d.-.....d-d-c-c-c..-....",
        "c.G.c..-c.A.c..-c.B.c..-c.B.c..-G.d.A.d.B.d.c.d.B.d.A.d.B.d.G.d.",
        "c.G.c..-c.A.c..-c.B.c..-c.B.c..-G...A...B...c...B...G...c.d.B.G.",
        "A.d.B.d.A.d.G..-A.d.c.B.A.d.c..-A.d.B.d.A.d.G..-d.c.B.c.d.c.B..-",
        "G...A...B...A...G...A...B...A..-c-c-c-B-A-B-G.-.A.A.B.c.A-A-B-c-",
        "A.d.B.d.A.d.G..-A.d.c.B.A.d.c..-A.d.B.d.A.d.G..-d.c.B.c.d.c.B..-",
        "G...A...B...A...G...A...B...A..-G.A.B.c.d.-.....d-d-c-c-c..-....",
    },
    {
        "................................................................",
        "................................................................",
        "................................................................",
        "................................................c-c-............",
        "................................................................",
        "................................................................",
        "................................................................",
        "................................................................",
        "................................................................",
        "................................................c-c-............",
    },
};

enum { LEAD = 1, SECOND, BASS, KICK, SNARE, HIHAT, INSTRUMENTS = HIHAT };

static struct {
    const char* file;
    int vol;
    const char* name;
    signed char data[8192];
    uint32_t len, speed;
    int loop;
} bank[INSTRUMENTS] = {
    { .file = "PULSE25.ITS", .vol = 36 },
    { .file = "SQUARE.ITS", .vol = 22 },
    { .file = "TRIANGLE.ITS", .vol = 60 },
    { .file = "KICK.ITS", .vol = 44 },
    { .file = "SNARE.ITS", .vol = 20 },
    { .file = "HIHAT.ITS", .vol = 16 },
};

struct cell {
    int note, instrument;
};

void keepsample(const char* file, const char* name, const signed char* data, uint32_t len, int loop, uint32_t speed)
{
    for (size_t i = 0; i < COUNT(bank); i++)
        if (!strcmp(bank[i].file, file) && len <= sizeof bank[i].data) {
            bank[i].name = name;
            bank[i].len = len;
            bank[i].speed = speed;
            bank[i].loop = loop;
            memcpy(bank[i].data, data, len);
        }
}

static struct cell cellat(int pattern, int row, int voice)
{
    static const char names[] = "GABcdefgab";
    static const int notes[] = { 55, 57, 59, 60, 62, 64, 65, 67, 69, 71 };
    static const int instruments[] = { LEAD, SECOND, BASS, BASS };
    char c = score[voice][pattern][row];
    if (c == '-')
        return (struct cell) { CUT, 0 };
    if (c != '.')
        return (struct cell) { notes[strchr(names, c) - names], instruments[voice] };
    if (voice == VOICES - 1 && pattern > 0 && row % 4 == 0 && (row < 48 || !strchr(score[voice][pattern], 'c')))
        return (struct cell) { 60, row % 8 == 0 ? KICK : pattern == 4 || pattern == 5 ? SNARE : HIHAT };
    return (struct cell) { 0, 0 };
}

static void put16(unsigned char* p, unsigned v)
{
    p[0] = v & 0xff;
    p[1] = (v >> 8) & 0xff;
}

static void big16(unsigned char* p, unsigned v)
{
    p[0] = (v >> 8) & 0xff;
    p[1] = v & 0xff;
}

static void text(unsigned char* p, const char* s, size_t max)
{
    size_t n = strlen(s);
    memcpy(p, s, n < max ? n : max);
}

static size_t mod(unsigned char* o)
{
    unsigned char* p = o + 20;
    text(o, "Satie Grand Escalier", 20);
    for (int i = 0; i < 31; i++, p += 30) {
        big16(p + 28, 1);
        if (i >= INSTRUMENTS)
            continue;
        text(p, bank[i].name, 21);
        big16(p + 22, bank[i].len / 2);
        p[25] = (unsigned char)bank[i].vol;
        if (bank[i].loop)
            big16(p + 28, bank[i].len / 2);
    }
    p[0] = PATTERNS;
    p[1] = 127;
    for (int i = 0; i < PATTERNS; i++)
        p[2 + i] = (unsigned char)i;
    memcpy(p + 130, "M.K.", 4);
    p += 134;
    for (int i = 0; i < PATTERNS * ROWS * VOICES; i++, p += 4) {
        struct cell c = cellat(i / (ROWS * VOICES), i / VOICES % ROWS, i % VOICES);
        if (c.note == CUT) {
            p[2] = 0xc;
        } else if (c.note) {
            double rate = 16574.0 * pow(2, (c.note - 60) / 12.0) * bank[c.instrument - 1].speed / bank[0].speed;
            static const int periods[] = {
                428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
                214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
            };
            int best = 0;
            for (size_t k = 1; k < COUNT(periods); k++)
                if (fabs(log(3546895 / rate / periods[k])) < fabs(log(3546895 / rate / periods[best])))
                    best = (int)k;
            big16(p, (unsigned)periods[best]);
            p[2] = (unsigned char)(c.instrument << 4);
        }
        if (i == 1) {
            p[2] |= 0xf;
            p[3] = TEMPO;
        }
    }
    for (int i = 0; i < INSTRUMENTS; i++) {
        memcpy(p, bank[i].data, bank[i].len & ~1u);
        if (!bank[i].loop)
            p[0] = p[1] = 0;
        p += bank[i].len & ~1u;
    }
    return (size_t)(p - o);
}

static size_t xm(unsigned char* o)
{
    unsigned char* p = o + 336;
    text(o, "Extended Module: Satie Grand Escalier\x1a" "Tiny Hat", 60);
    put16(o + 58, 0x104);
    put32(o + 60, 276);
    put16(o + 64, PATTERNS);
    put16(o + 68, VOICES);
    put16(o + 70, PATTERNS);
    put16(o + 72, INSTRUMENTS);
    put16(o + 74, 1);
    put16(o + 76, 6);
    put16(o + 78, TEMPO);
    for (int i = 0; i < PATTERNS; i++)
        o[80 + i] = (unsigned char)i;
    for (int i = 0; i < PATTERNS; i++) {
        unsigned char* h = p;
        put32(p, 9);
        put16(p + 5, ROWS);
        p += 9;
        for (int j = 0; j < ROWS * VOICES; j++) {
            struct cell c = cellat(i, j / VOICES, j % VOICES);
            *p++ = (unsigned char)(0x80 | (c.note ? 1 : 0) | (c.instrument ? 2 : 0));
            if (c.note)
                *p++ = (unsigned char)(c.note == CUT ? 97 : c.note - 11);
            if (c.instrument)
                *p++ = (unsigned char)c.instrument;
        }
        put16(h + 7, (unsigned)(p - h - 9));
    }
    for (int i = 0; i < INSTRUMENTS; i++) {
        double semitones = 12 * log2(bank[i].speed / 8363.0);
        int relative = (int)lround(semitones), last = 0;
        put32(p, 263);
        text(p + 4, bank[i].name, 22);
        put16(p + 27, 1);
        put32(p + 29, 40);
        p += 263;
        put32(p, bank[i].len);
        put32(p + 8, bank[i].loop ? bank[i].len : 0);
        p[12] = (unsigned char)bank[i].vol;
        p[13] = (unsigned char)lround((semitones - relative) * 128);
        p[14] = (unsigned char)bank[i].loop;
        p[15] = 128;
        p[16] = (unsigned char)relative;
        text(p + 18, bank[i].name, 22);
        p += 40;
        for (uint32_t k = 0; k < bank[i].len; k++) {
            *p++ = (unsigned char)(bank[i].data[k] - last);
            last = bank[i].data[k];
        }
    }
    return (size_t)(p - o);
}

static size_t it(unsigned char* o)
{
    unsigned char *offsets = o + 192 + PATTERNS + 1, *p = offsets + 4 * (INSTRUMENTS + PATTERNS), *headers = p;
    memcpy(o, "IMPM", 4);
    text(o + 4, "Marche du Grand Escalier", 25);
    o[30] = 4;
    o[31] = 16;
    put16(o + 32, PATTERNS + 1);
    put16(o + 36, INSTRUMENTS);
    put16(o + 38, PATTERNS);
    put16(o + 40, 0x214);
    put16(o + 42, 0x200);
    put16(o + 44, 9);
    o[48] = 128;
    o[49] = 64;
    o[50] = 6;
    o[51] = TEMPO;
    o[52] = 128;
    for (int i = 0; i < 64; i++) {
        o[64 + i] = i < VOICES ? 32 : 160;
        o[128 + i] = 64;
    }
    for (int i = 0; i < PATTERNS; i++)
        o[192 + i] = (unsigned char)i;
    o[192 + PATTERNS] = 255;
    p += 80 * INSTRUMENTS;
    for (int i = 0; i < PATTERNS; i++) {
        unsigned char* h = p;
        put32(offsets + 4 * (INSTRUMENTS + i), (uint32_t)(p - o));
        put16(p + 2, ROWS);
        p += 8;
        for (int j = 0; j < ROWS; j++) {
            for (int k = 0; k < VOICES; k++) {
                struct cell c = cellat(i, j, k);
                if (!c.note)
                    continue;
                *p++ = (unsigned char)(0x81 + k);
                *p++ = c.instrument ? 3 : 1;
                *p++ = (unsigned char)(c.note == CUT ? 254 : c.note);
                if (c.instrument)
                    *p++ = (unsigned char)c.instrument;
            }
            *p++ = 0;
        }
        put16(h, (unsigned)(p - h - 8));
    }
    for (int i = 0; i < INSTRUMENTS; i++) {
        unsigned char* h = headers + 80 * i;
        put32(offsets + 4 * i, (uint32_t)(h - o));
        imps(h, bank[i].file, bank[i].name, bank[i].len, bank[i].loop, bank[i].speed, bank[i].vol);
        put32(h + 0x48, (uint32_t)(p - o));
        memcpy(p, bank[i].data, bank[i].len);
        p += bank[i].len;
    }
    return (size_t)(p - o);
}

int savesongs(const char* dir)
{
    static const struct {
        const char* ext;
        size_t (*make)(unsigned char*);
    } formats[] = { { "mod", mod }, { "xm", xm }, { "it", it } };
    static unsigned char out[1 << 17];
    char path[512];
    int err = 0;
    for (size_t i = 0; i < COUNT(formats); i++) {
        FILE* f;
        memset(out, 0, sizeof out);
        size_t n = formats[i].make(out);
        snprintf(path, sizeof path, "%s/satie-marche.%s", dir, formats[i].ext);
        if (!(f = fopen(path, "wb")))
            return 1;
        err |= fwrite(out, 1, n, f) != n;
        err |= fclose(f) != 0;
    }
    return err;
}
