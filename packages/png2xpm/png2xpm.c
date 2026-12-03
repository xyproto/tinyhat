#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char letters[] = " .+@#$%&*=-;>,')!~{]^/(_:<[}|1234567890abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ`?";
#define NLETTERS ((int)sizeof(letters) - 1)
#define NONE 0xffffffffu

static int pos(char c)
{
    return (int)(strchr(letters, c) - letters);
}

static void inc(char* s)
{
    size_t n = strlen(s);
    if (n == 0) {
        s[0] = letters[0];
        s[1] = 0;
        return;
    }
    char last = s[n - 1];
    if (n == 1) {
        if (last != letters[NLETTERS - 1]) {
            s[0] = letters[(pos(last) + 1) % NLETTERS];
            return;
        }
        s[0] = s[1] = letters[0];
        s[2] = 0;
        return;
    }
    if (last == letters[NLETTERS - 1]) {
        s[n - 1] = 0;
        inc(s);
        size_t m = strlen(s);
        s[m] = letters[0];
        s[m + 1] = 0;
        return;
    }
    s[n - 1] = letters[pos(last) + 1];
}

static int valid(const char* s)
{
    size_t n = strlen(s);
    return !(strstr(s, "??") || strstr(s, "/*") || strstr(s, "//") || strstr(s, "*/") || s[0] == '*' || s[n - 1] == '*'
        || s[0] == '/' || s[n - 1] == '/' || s[0] == '?' || s[n - 1] == '?');
}

static void next(char* s)
{
    do
        inc(s);
    while (!valid(s));
}

static void hexname(uint32_t c, char* out)
{
    if (c == NONE) {
        strcpy(out, "None");
        return;
    }
    unsigned r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    if (r == 0 && g == 0 && b == 0)
        strcpy(out, "black");
    else if (r == 0 && g == 0 && b == 255)
        strcpy(out, "blue");
    else if (r == 0 && g == 255 && b == 0)
        strcpy(out, "green");
    else if (r == 255 && g == 255 && b == 255)
        strcpy(out, "white");
    else if (r == 255 && g == 0 && b == 0)
        strcpy(out, "red");
    else
        sprintf(out, "#%02x%02x%02x", r, g, b);
}

static int cmp(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

static size_t palette(const uint32_t* px, size_t n, uint32_t* pal)
{
    memcpy(pal, px, n * sizeof(*px));
    qsort(pal, n, sizeof(*pal), cmp);
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (k == 0 || pal[i] != pal[k - 1])
            pal[k++] = pal[i];
    return k;
}

static size_t find(const uint32_t* pal, size_t k, uint32_t c)
{
    size_t lo = 0, hi = k;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (pal[mid] < c)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

int main(int argc, char** argv)
{
    const char *out = "-", *in = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--v")) {
            puts("png2xpm 1.3.1");
            return 0;
        } else if ((!strcmp(argv[i], "-o") || !strcmp(argv[i], "--o")) && i + 1 < argc)
            out = argv[++i];
        else if (!strncmp(argv[i], "-o=", 3))
            out = argv[i] + 3;
        else if (!in)
            in = argv[i];
    }
    if (!in) {
        fprintf(stderr, "An input PNG filename is required.\n");
        return 1;
    }

    const char* src = strcmp(out, "-") ? out : in;
    const char* base = strrchr(src, '/') ? strrchr(src, '/') + 1 : src;
    char name[256] = "";
    const char* dot = strrchr(base, '.');
    size_t blen = dot && dot != base ? (size_t)(dot - base) : strlen(base);
    size_t nl = 0;
    for (size_t i = 0; i < blen && nl + 1 < sizeof(name); i++) {
        char c = base[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
            name[nl++] = c;
    }
    name[nl] = 0;
    if (!nl)
        strcpy(name, "img");

    png_image img;
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&img, in)) {
        fprintf(stderr, "error: %s\n", img.message);
        return 1;
    }
    img.format = PNG_FORMAT_RGBA;
    size_t w = img.width, h = img.height, n = w * h;
    uint8_t* rgba = malloc(PNG_IMAGE_SIZE(img));
    uint32_t *px = malloc(n * sizeof(*px)), *pal = malloc(n * sizeof(*pal));
    if (!rgba || !px || !pal || !png_image_finish_read(&img, NULL, rgba, 0, NULL)) {
        fprintf(stderr, "error: %s\n", img.message[0] ? img.message : "out of memory");
        return 1;
    }
    for (int bits = 8;; bits--) {
        uint32_t mask = (0xffu << (8 - bits)) & 0xffu;
        for (size_t i = 0; i < n; i++) {
            const uint8_t* p = rgba + 4 * i;
            px[i] = p[3] < 128 ? NONE : (uint32_t)(p[0] & mask) << 16 | (uint32_t)(p[1] & mask) << 8 | (p[2] & mask);
        }
        size_t k = palette(px, n, pal);
        if (k <= 256 || bits == 1)
            break;
    }
    size_t k = palette(px, n, pal);
    if (k > 1 && pal[k - 1] == NONE) {
        memmove(pal + 1, pal, (k - 1) * sizeof(*pal));
        pal[0] = NONE;
    }

    char top[16] = "";
    strcpy(top, " ");
    for (size_t i = 0; i + 1 < k; i++)
        next(top);
    int cpp = (int)strlen(top);

    char(*codes)[16] = calloc(k, sizeof(*codes));
    char code[16];
    memset(code, letters[0], (size_t)cpp);
    code[cpp] = 0;
    FILE* f = strcmp(out, "-") ? fopen(out, "w") : stdout;
    if (!f || !codes) {
        perror(out);
        return 1;
    }
    fprintf(f, "/* XPM */\nstatic char *%s[] = {\n/* Values */\n\"%zu %zu %zu %d\",\n/* Colors */\n", name, w, h, k, cpp);
    for (size_t i = 0; i < k; i++) {
        size_t t = strlen(code);
        while (t > 0 && code[t - 1] == ' ')
            t--;
        size_t lead = strspn(code, " ");
        if (lead || t < strlen(code)) {
            char tmp[16];
            size_t len = t > lead ? t - lead : 0;
            memcpy(tmp, code + lead, len);
            memset(tmp + len, ' ', (size_t)cpp - len);
            tmp[cpp] = 0;
            strcpy(code, tmp);
        }
        char hex[16];
        hexname(pal[i], hex);
        fprintf(f, "\"%s c %s\",\n", code, hex);
        strcpy(codes[i], code);
        next(code);
    }
    fprintf(f, "/* Pixels */\n");
    for (size_t y = 0; y < h; y++) {
        fputc('"', f);
        for (size_t x = 0; x < w; x++) {
            uint32_t c = px[y * w + x];
            size_t i = c == NONE ? 0 : find(pal + (pal[0] == NONE), k - (pal[0] == NONE), c) + (pal[0] == NONE);
            fputs(codes[i], f);
        }
        fputs(y + 1 < h ? "\",\n" : "\"\n", f);
    }
    fputs("};\n", f);
    return f != stdout && fclose(f) ? 1 : 0;
}
