#define _GNU_SOURCE
#include <drm/drm.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/utsname.h>
#include <termios.h>
#include <unistd.h>

#include "qrcodegen.h"

#define REPO "https://github.com/xyproto/tinyhat/issues/new"
#define MAXLOG 12
#define MAXFACTS 8
#define KEPT 256
#define LINE 160
#define QR_MAX_VERSION 25

static char ring[KEPT][LINE];
static int level[KEPT], rank[KEPT];
static int nkept;
static char (*logs)[LINE] = ring;
static int nlogs;
static char facts[MAXFACTS][LINE];
static int nfacts;
static struct termios saved;
static int raw;

static const uint8_t font[] = {
#embed "font.psf"
};

static const uint8_t small_font[] = {
#embed "burnfont.raw"
};

static const uint32_t palette[16] = { 0x000000, 0xaa0000, 0x00aa00, 0xaa5500, 0x0000aa, 0xaa00aa, 0x00aaaa, 0xc8c8c8,
    0x555555, 0xff5555, 0x55ff55, 0xffff55, 0x5555ff, 0xff55ff, 0x55ffff, 0xffffff };

static struct {
    int fd, rows, cols, zoom, x, y, turn, mm, cw, ch, small;
    uint32_t w, h, pitch, fb;
    uint8_t* map;
    int row, col, fg, bg, bold;
    char esc[64];
    size_t nesc;
    uint32_t rune;
    int more;
} scr = { .fd = -1, .fg = 7 };

static void fill(int x, int y, int w, int h, uint32_t color)
{
    int x1 = x + w < (int)scr.w ? x + w : (int)scr.w, y1 = y + h < (int)scr.h ? y + h : (int)scr.h;
    int l = x, t = y, r = x1, b = y1;
    if (scr.turn == 1)
        l = (int)scr.w - x1, t = (int)scr.h - y1, r = (int)scr.w - x, b = (int)scr.h - y;
    else if (scr.turn == 2)
        l = y, t = (int)scr.w - x1, r = y1, b = (int)scr.w - x;
    else if (scr.turn == 3)
        l = (int)scr.h - y1, t = x, r = (int)scr.h - y, b = x1;
    for (int j = t; j < b; j++) {
        uint32_t* p = (uint32_t*)(void*)(scr.map + (size_t)j * scr.pitch);
        for (int i = l; i < r; i++)
            p[i] = color;
    }
}

static uint32_t mix(uint32_t a, uint32_t b, uint32_t level)
{
    uint32_t c = 0;
    for (int i = 0; i < 24; i += 8)
        c |= ((a >> i & 255) * level + (b >> i & 255) * (255 - level)) / 255 << i;
    return c;
}

static void put(uint32_t rune)
{
    if (rune == '\n')
        return;
    if (scr.row >= 0 && scr.row < scr.rows && scr.col >= 0 && scr.col < scr.cols) {
        int z = scr.zoom, x = scr.x + scr.col * scr.cw, y = scr.y + scr.row * scr.ch;
        uint32_t f = palette[scr.bold && scr.fg == 7 ? 15 : scr.fg], b = palette[scr.bg];
        int top = rune == 0x2580 || rune == 0x2588, low = rune == 0x2584 || rune == 0x2588;
        fill(x, y, scr.cw, scr.ch / 2, top ? f : b);
        fill(x, y + scr.ch / 2, scr.cw, scr.ch / 2, low ? f : b);
        if (scr.small && !top && !low) {
            if (rune > ' ')
                for (int i = 0; i < 49; i++)
                    fill(x + i % 7, y + i / 7, 1, 1, mix(f, b, small_font[((rune < 127 ? rune : '?') - 33) * 49 + i]));
        } else if (!top && !low) {
            uint32_t head;
            memcpy(&head, font + 8, 4);
            const uint8_t* g = font + head + 16 * (rune > ' ' && rune < 127 ? rune : rune < 127 ? ' ' : '?');
            for (int r = 0; r < 16; r++)
                for (int c = 0; c < 8; c++)
                    if (g[r] >> (7 - c) & 1)
                        fill(x + c * z, y + r * z, z, z, f);
        }
    }
    scr.col++;
}

static void escape(char end)
{
    int v[8] = { 0 }, n = 0;
    for (char* s = scr.esc; n < 8; n++) {
        v[n] = (int)strtol(s, &s, 10);
        if (*s++ != ';') {
            n++;
            break;
        }
    }
    if (end == 'H') {
        scr.row = v[0] ? v[0] - 1 : 0;
        scr.col = v[1] ? v[1] - 1 : 0;
    } else if (end == 'J') {
        fill(0, 0, (int)scr.w, (int)scr.h, palette[scr.bg]);
    }
    for (int i = 0; end == 'm' && i < n; i++) {
        if (v[i] == 0) {
            scr.fg = 7;
            scr.bg = scr.bold = 0;
        } else if (v[i] == 1) {
            scr.bold = 1;
        } else if (v[i] >= 30 && v[i] <= 37) {
            scr.fg = v[i] - 30;
        } else if (v[i] >= 40 && v[i] <= 47) {
            scr.bg = v[i] - 40;
        } else if (v[i] >= 90 && v[i] <= 97) {
            scr.fg = v[i] - 82;
        } else if (v[i] >= 100 && v[i] <= 107) {
            scr.bg = v[i] - 92;
        }
    }
}

static void show(void)
{
    struct drm_mode_fb_dirty_cmd dirty = { .fb_id = scr.fb };
    ioctl(scr.fd, DRM_IOCTL_MODE_DIRTYFB, &dirty);
}

static ssize_t screen_write(void* unused, const char* s, size_t n)
{
    (void)unused;
    (void)!write(1, s, n);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\033') {
            scr.nesc = 1;
        } else if (scr.nesc) {
            if (scr.nesc == 1 && c == '[') {
                scr.nesc = 2;
            } else if (c >= '@' || scr.nesc - 2 >= sizeof(scr.esc) - 1) {
                scr.esc[scr.nesc - 2] = '\0';
                scr.nesc = 0;
                escape((char)c);
            } else {
                scr.esc[scr.nesc++ - 2] = (char)c;
            }
        } else if (c < 0x80) {
            put(c);
        } else if (c >= 0xc0) {
            scr.more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
            scr.rune = c & (0x3f >> scr.more);
        } else if (scr.more) {
            scr.rune = scr.rune << 6 | (c & 0x3f);
            if (!--scr.more)
                put(scr.rune);
        }
    }
    show();
    return (ssize_t)n;
}

static int panel_turn(int fd, uint32_t conn)
{
    uint32_t props[64];
    uint64_t values[64];
    struct drm_mode_modeinfo mode;
    struct drm_mode_get_connector c = { .connector_id = conn, .modes_ptr = (uintptr_t)&mode, .count_modes = 1,
        .props_ptr = (uintptr_t)props, .prop_values_ptr = (uintptr_t)values, .count_props = 64 };
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0 || c.count_props > 64)
        return 0;
    for (uint32_t i = 0; i < c.count_props; i++) {
        struct drm_mode_get_property p = { .prop_id = props[i] };
        if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &p) == 0 && strcmp(p.name, "panel orientation") == 0)
            return values[i] <= 3 ? (int)values[i] : 0;
    }
    return 0;
}

static int open_card(const char* path)
{
    uint32_t conns[32], crtcs[32], encs[32];
    struct drm_mode_modeinfo modes[128];
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return 0;
    int master = -1;
    for (int i = 0; i < 30 && (master = ioctl(fd, DRM_IOCTL_SET_MASTER, 0)) < 0; i++)
        usleep(100000);
    struct drm_mode_card_res res = { .connector_id_ptr = (uintptr_t)conns, .crtc_id_ptr = (uintptr_t)crtcs,
        .encoder_id_ptr = (uintptr_t)encs, .count_connectors = 32, .count_crtcs = 32, .count_encoders = 32 };
    if (master < 0 || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        res.count_connectors = 0;
    for (uint32_t i = 0; i < res.count_connectors && i < 32; i++) {
        struct drm_mode_get_connector probe = { .connector_id = conns[i] };
        ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &probe);
        uint32_t ids[16];
        struct drm_mode_get_connector c = { .connector_id = conns[i], .modes_ptr = (uintptr_t)modes, .count_modes = 128,
            .encoders_ptr = (uintptr_t)ids, .count_encoders = 16 };
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0 || c.connection != 1 || !c.count_modes || c.count_modes > 128)
            continue;
        struct drm_mode_modeinfo* mode = modes;
        for (uint32_t m = 0; m < c.count_modes; m++)
            if (modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                mode = &modes[m];
                break;
            }
        uint32_t crtc = 0;
        for (uint32_t e = 0; e < c.count_encoders && e < 16 && !crtc; e++) {
            struct drm_mode_get_encoder enc = { .encoder_id = ids[e] };
            if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) < 0)
                continue;
            for (uint32_t k = 0; k < res.count_crtcs && k < 32 && !crtc; k++)
                if (enc.possible_crtcs >> k & 1)
                    crtc = crtcs[k];
        }
        struct drm_mode_create_dumb d = { .width = mode->hdisplay, .height = mode->vdisplay, .bpp = 32 };
        if (!crtc || ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &d) < 0)
            continue;
        struct drm_mode_fb_cmd fb = { .width = d.width, .height = d.height, .pitch = d.pitch, .bpp = 32, .depth = 24,
            .handle = d.handle };
        struct drm_mode_map_dumb map = { .handle = d.handle };
        if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb) < 0 || ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0)
            continue;
        void* p = mmap64(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off64_t)map.offset);
        struct drm_mode_crtc set = { .set_connectors_ptr = (uintptr_t)&conns[i], .count_connectors = 1, .crtc_id = crtc,
            .fb_id = fb.fb_id, .mode_valid = 1, .mode = *mode };
        if (p == MAP_FAILED)
            continue;
        memset(p, 0, d.size);
        if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &set) < 0)
            continue;
        scr.fd = fd;
        scr.turn = panel_turn(fd, conns[i]);
        scr.w = scr.turn >= 2 ? d.height : d.width;
        scr.h = scr.turn >= 2 ? d.width : d.height;
        scr.mm = (int)(scr.turn >= 2 ? c.mm_width : c.mm_height);
        scr.pitch = d.pitch;
        scr.fb = fb.fb_id;
        scr.map = p;
        return 1;
    }
    close(fd);
    return 0;
}

static int open_screen(int* rows, int* cols)
{
    char path[32];
    int found = 0;
    for (int i = 0; i < 8 && !found; i++) {
        snprintf(path, sizeof(path), "/dev/dri/card%d", i);
        found = open_card(path);
    }
    if (!found)
        return 0;
    scr.zoom = (int)scr.h / 540;
    while (scr.zoom > 1 && ((int)scr.w / (8 * scr.zoom) < 80 || (int)scr.h / (16 * scr.zoom) < 25))
        scr.zoom--;
    if (scr.zoom < 1)
        scr.zoom = 1;
    scr.small = scr.w < 640;
    scr.cw = scr.small ? 7 : 8 * scr.zoom;
    scr.ch = scr.small ? 8 : 16 * scr.zoom;
    scr.cols = (int)scr.w / scr.cw;
    scr.rows = (int)scr.h / scr.ch;
    scr.x = ((int)scr.w - scr.cols * scr.cw) / 2;
    scr.y = ((int)scr.h - scr.rows * scr.ch) / 2;
    FILE* f = fopencookie(NULL, "w", (cookie_io_functions_t) { .write = screen_write });
    if (!f)
        return 0;
    setvbuf(f, NULL, _IOFBF, 1 << 16);
    fflush(stdout);
    stdout = f;
    *rows = scr.rows;
    *cols = scr.cols;
    return 1;
}

static int pressed(uint16_t code)
{
    static const char letters[] = "qwertyuiop\0\0\0\0asdfghjkl\0\0\0\0\0zxcvbnm";
    if (code == KEY_ENTER || code == KEY_KPENTER || code == BTN_SOUTH)
        return '\n';
    return code >= KEY_Q && code - KEY_Q < (int)sizeof(letters) ? letters[code - KEY_Q] : 0;
}

static int read_key(int ms)
{
    static int keyboards[32] = { [0 ... 31] = -1 };
    struct pollfd p[33];
    for (int i = 0; i < 32; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        if (keyboards[i] < 0 && scr.fd >= 0)
            keyboards[i] = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        p[i] = (struct pollfd) { .fd = keyboards[i], .events = POLLIN };
    }
    p[32] = (struct pollfd) { .fd = scr.fd < 0 || raw ? 0 : -1, .events = POLLIN };
    int r = poll(p, 33, ms);
    if (r <= 0)
        return r;
    char c = 0;
    if (p[32].revents) {
        if (read(0, &c, 1) == 1)
            return (unsigned char)c;
        usleep(100000);
    }
    for (int i = 0; i < 32; i++) {
        struct input_event e;
        ssize_t n;
        if (!p[i].revents)
            continue;
        while ((n = read(keyboards[i], &e, sizeof(e))) == sizeof(e))
            if (e.type == EV_KEY && e.value == 1 && pressed(e.code))
                return pressed(e.code);
        if (n >= 0 || errno != EAGAIN) {
            close(keyboards[i]);
            keyboards[i] = -1;
        }
    }
    return 0;
}

static uint32_t crc32(const char* s)
{
    uint32_t c = 0xffffffffu;
    for (; *s; s++) {
        c ^= (unsigned char)*s;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

static void hide_addresses(char* s)
{
    for (; *s; s++) {
        int i = 0;
        while (i < 17 && (i % 3 == 2 ? s[i] == ':' : isxdigit((unsigned char)s[i])))
            i++;
        if (i == 17 && !isxdigit((unsigned char)s[17]))
            for (i = 0; i < 17; i++)
                if (i % 3 != 2)
                    s[i] = 'x';
    }
}

static int severity(const char* s, int l)
{
    static const char* const bad[] = { "error", "fail", "cannot", "unable", "panic", "not found", "timed out", "timeout",
        "bug:", "oops", "segfault", "out of memory" };
    if (l >= 0 && l <= 3)
        return 2;
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        if (strcasestr(s, bad[i]))
            return 2;
    return l == 4;
}

static void read_logs(const char* path)
{
    static char all[KEPT][LINE];
    static int severities[KEPT];
    char line[1024];
    int n = 0;
    FILE* f = path && *path ? fopen(path, "r") : NULL;
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char* s = line;
        int l = -1;
        line[strcspn(line, "\r\n")] = '\0';
        if (s[0] == '<' && isdigit((unsigned char)s[1])) {
            l = (int)strtol(s + 1, &s, 10) & 7;
            s += *s == '>';
        }
        if (!*s || strcasestr(s, "serial"))
            continue;
        hide_addresses(s);
        snprintf(all[n % KEPT], LINE, "%s", s);
        severities[n % KEPT] = severity(s, l);
        n++;
    }
    fclose(f);
    nkept = n < KEPT ? n : KEPT;
    for (int i = 0; i < nkept; i++) {
        int from = (n - nkept + i) % KEPT;
        memcpy(ring[i], all[from], LINE);
        level[i] = severities[from];
    }
    nlogs = nkept < MAXLOG ? nkept : MAXLOG;
    logs = ring + nkept - nlogs;
    int place = 0;
    if (nkept)
        rank[nkept - 1] = ++place;
    for (int want = 2; want >= 0; want--)
        for (int i = nkept - 2; i >= 0; i--)
            if (level[i] == want)
                rank[i] = ++place;
}

static int read_file(const char* path, char* out, size_t len)
{
    FILE* f = fopen(path, "r");
    size_t n = f ? fread(out, 1, len - 1, f) : 0;
    if (f)
        fclose(f);
    out[n] = '\0';
    out[strcspn(out, "\n")] = '\0';
    for (n = strlen(out); n && out[n - 1] == ' ';)
        out[--n] = '\0';
    return n > 0;
}

static int read_field(const char* path, const char* key, char* out, size_t len)
{
    char line[512];
    FILE* f = fopen(path, "r");
    int found = 0;
    while (f && !found && fgets(line, sizeof(line), f)) {
        char* v = strchr(line, ':');
        if (strncmp(line, key, strlen(key)) || !v)
            continue;
        v += 1 + strspn(v + 1, " \t");
        v[strcspn(v, "\n")] = '\0';
        snprintf(out, len, "%s", v);
        found = 1;
    }
    if (f)
        fclose(f);
    return found;
}

static void add(char* out, const char* sep, const char* s)
{
    size_t n = strlen(out);
    if (*s)
        snprintf(out + n, LINE - n, "%s%s", n && out[n - 1] != ' ' ? sep : "", s);
}

static void fact_machine(char* out)
{
    char a[80], b[80], c[128];
    if (!read_file("/proc/device-tree/model", c, sizeof(c))) {
        read_file("/sys/class/dmi/id/sys_vendor", a, sizeof(a));
        read_file("/sys/class/dmi/id/product_name", b, sizeof(b));
        snprintf(c, sizeof(c), "%s%s%s", a, *a && *b ? " " : "", b);
    }
    add(out, ", ", c);
    if (read_field("/proc/cpuinfo", "model name", c, sizeof(c)))
        add(out, ", ", c);
    if (read_field("/proc/meminfo", "MemTotal", c, sizeof(c))) {
        snprintf(a, sizeof(a), "%ld MB RAM", strtol(c, NULL, 10) / 1024);
        add(out, ", ", a);
    }
}

static void driver_of(const char* dir, char* out, size_t len)
{
    char path[320], target[256];
    snprintf(path, sizeof(path), "%s/driver", dir);
    ssize_t n = readlink(path, target, sizeof(target) - 1);
    target[n > 0 ? n : 0] = '\0';
    char* base = strrchr(target, '/');
    snprintf(out, len, "%s", base ? base + 1 : "no driver");
}

static void fact_graphics(char* out)
{
    char path[320], class[16], vendor[16], device[16], drv[64], one[128];
    DIR* d = opendir("/sys/bus/pci/devices");
    int found = 0;
    for (struct dirent* e; d && (e = readdir(d));) {
        snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/class", e->d_name);
        if (e->d_name[0] == '.' || !read_file(path, class, sizeof(class)) || strncmp(class, "0x03", 4))
            continue;
        snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/vendor", e->d_name);
        read_file(path, vendor, sizeof(vendor));
        snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/device", e->d_name);
        read_file(path, device, sizeof(device));
        snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s", e->d_name);
        driver_of(path, drv, sizeof(drv));
        snprintf(one, sizeof(one), "%.4s:%.4s %s", strlen(vendor) > 2 ? vendor + 2 : "?",
            strlen(device) > 2 ? device + 2 : "?", drv);
        add(out, ", ", one);
        found = 1;
    }
    if (d)
        closedir(d);
    for (int i = 0; i < 4 && !found; i++) {
        snprintf(path, sizeof(path), "/sys/class/drm/card%d/device", i);
        driver_of(path, drv, sizeof(drv));
        if (strcmp(drv, "no driver"))
            add(out, ", ", drv);
    }
}

static void fact_start(char* out, const char* machine)
{
    static const char* const shown[] = { "tinyhat.", "nomodeset", "init=", "acpi", "noapic", "nolapic", "pci=", "video=",
        "systemd.unit=", "single" };
    char line[2048], up[32];
    if (strstr(machine, "86"))
        add(out, ", ", access("/sys/firmware/efi", F_OK) == 0 ? "UEFI" : "BIOS");
    if (read_file("/proc/uptime", line, sizeof(line))) {
        snprintf(up, sizeof(up), "up %ld s", strtol(line, NULL, 10));
        add(out, ", ", up);
    }
    read_file("/proc/cmdline", line, sizeof(line));
    for (char* a = strtok(line, " "); a; a = strtok(NULL, " "))
        for (size_t i = 0; i < sizeof(shown) / sizeof(*shown); i++)
            if (!strncmp(a, shown[i], strlen(shown[i]))) {
                add(out, " ", a);
                break;
            }
}

static void fact_drives(char* out)
{
    char path[320], sectors[32], model[64], one[128];
    DIR* d = opendir("/sys/block");
    for (struct dirent* e; d && (e = readdir(d));) {
        const char* n = e->d_name;
        if (n[0] == '.' || !strncmp(n, "loop", 4) || !strncmp(n, "ram", 3) || !strncmp(n, "zram", 4)
            || (strstr(n, "boot") && !strncmp(n, "mmcblk", 6)))
            continue;
        snprintf(path, sizeof(path), "/sys/block/%s/size", n);
        read_file(path, sectors, sizeof(sectors));
        snprintf(path, sizeof(path), "/sys/block/%s/device/model", n);
        read_file(path, model, sizeof(model));
        snprintf(one, sizeof(one), "%.20s %.1f GB%s%s", n, (double)strtoll(sectors, NULL, 10) * 512 / 1e9,
            *model ? " " : "", model);
        add(out, ", ", one);
    }
    if (d)
        closedir(d);
    if (!strcmp(out, "Drives: "))
        add(out, "", "none found");
}

static void os_field(const char* key, char* out, size_t len)
{
    char line[256];
    size_t k = strlen(key);
    FILE* f = fopen("/etc/os-release", "r");
    snprintf(out, len, "?");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, key, k) && line[k] == '=') {
            char* v = line + k + 1;
            v[strcspn(v, "\r\n")] = '\0';
            if (*v == '"') {
                v++;
                v[strcspn(v, "\"")] = '\0';
            }
            snprintf(out, len, "%s", v);
            break;
        }
    }
    fclose(f);
}

static void urlenc(char* out, size_t len, const char* in)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = strlen(out);
    for (; *in && o + 4 < len; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.~:/,", c)) {
            out[o++] = (char)c;
        } else if (c == ' ') {
            out[o++] = '+';
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
}

static void restore(void)
{
    if (raw)
        tcsetattr(0, TCSANOW, &saved);
    printf("\033[0m\033[?25h");
    fflush(stdout);
}

static void border(int cols, int on)
{
    printf("\033[1;1H\033[%sm%*s\033[0m", on ? "41" : "40", cols, "");
    printf("\033[6;1H\033[%sm%*s\033[0m", on ? "41" : "40", cols, "");
    for (int r = 2; r <= 5; r++) {
        printf("\033[%d;1H\033[%sm  \033[0m", r, on ? "41" : "40");
        printf("\033[%d;%dH\033[%sm  \033[0m", r, cols - 1, on ? "41" : "40");
    }
    fflush(stdout);
}

static void centered(int row, int cols, const char* s)
{
    int len = (int)strlen(s);
    printf("\033[%d;%dH%s", row, len < cols ? (cols - len) / 2 + 1 : 1, s);
}

static int wrapped(int row, int left, int right, int most, const char* s)
{
    int w = right - left;
    for (int i = 0; i < most && *s; i++) {
        int n = (int)strlen(s);
        if (n > w) {
            for (n = w; n > w / 2 && s[n] != ' '; n--)
                ;
            if (s[n] != ' ')
                n = w;
        }
        printf("\033[%d;%dH%.*s", row++, left, n, s);
        for (s += n; *s == ' '; s++)
            ;
    }
    return row;
}

static int draw_qr(const char* url, int top, int left, int rows, int cols, int side, int least)
{
    static uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
    static uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
    int m = side / 25, ok = 0;
    for (; side && m >= least && !ok; m -= !ok) {
        int v = (side / m - 21) / 4;
        v = v < QR_MAX_VERSION ? v : QR_MAX_VERSION;
        ok = qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_LOW, v, v, qrcodegen_Mask_AUTO, true);
    }
    if (side ? !ok : !qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, QR_MAX_VERSION,
            qrcodegen_Mask_AUTO, true))
        return 0;
    int size = qrcodegen_getSize(qr);
    int quiet = 2;
    int w = size + 2 * quiet;
    if (side) {
        int x0 = (side - size * m) / 2, y0 = (int)scr.h - side + x0;
        fflush(stdout);
        fill(0, (int)scr.h - side, side, side, palette[15]);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (qrcodegen_getModule(qr, x, y))
                    fill(x0 + x * m, y0 + y * m, m, m, palette[0]);
        show();
        return side / scr.cw + 1;
    }
    if (scr.fd >= 0) {
        int cw = scr.cw, ch = scr.ch;
        int across = (cols - left) * cw / w, down = (rows - top) * ch / w;
        m = across < down ? across : down;
        if (m < least)
            return 0;
        if (m > 2 * least && m > 8 * scr.zoom)
            m = 2 * least > 8 * scr.zoom ? 2 * least : 8 * scr.zoom;
        int x0 = scr.x + (left - 1) * cw, y0 = scr.y + (top - 1) * ch;
        fflush(stdout);
        fill(x0, y0, w * m, w * m, palette[15]);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (qrcodegen_getModule(qr, x, y))
                    fill(x0 + (x + quiet) * m, y0 + (y + quiet) * m, m, m, palette[0]);
        show();
        return (w * m + cw - 1) / cw;
    }
    if (w > cols - left || (w + 1) / 2 > rows - top)
        return 0;
    for (int y = -quiet, r = 0; y < size + quiet; y += 2, r++) {
        printf("\033[%d;%dH\033[30;47m", top + r, left);
        for (int x = -quiet; x < size + quiet; x++) {
            int a = qrcodegen_getModule(qr, x, y);
            int b = qrcodegen_getModule(qr, x, y + 1);
            printf("%s", a && b ? "█" : a ? "▀" : b ? "▄" : " ");
        }
        printf("\033[0m");
    }
    return w;
}

static const char* const penguin[] = {
    "..........rrrr..........",
    "..........rrrr..........",
    "........rrrrrrrr........",
    "........kkkkkkkk........",
    ".......kkkkkkkkkk.......",
    "......kkwwwkkwwwkk......",
    "......kkkkwkkwkkkk......",
    "......kkwwwyywwwkk......",
    ".......kkwwyywwkk.......",
    ".......kkkwwwwkkk.......",
    "......kkkwwwwwwkkk......",
    ".....kkkwwwwwwwwkkk.....",
    "....kkkwwwwwwwwwwkkk....",
    "...kkk.kwwwwwwwwk.kkk...",
    "..kk...kwwwwwwwwk...kk..",
    ".kk....kwwwwwwwwk....kk.",
    ".kk....kwwwwwwwwk....kk.",
    ".......kwwwwwwwwk.......",
    "......ykkwwwwwwkky......",
    ".....yyyykkkkkkyyyy.....",
    "......yyyy....yyyy......",
    "........................",
};

#define PENGUIN_W 24
#define PENGUIN_H ((int)(sizeof(penguin) / sizeof(*penguin)) / 2)

static int ega(char c)
{
    switch (c) {
    case 'k':
        return 8;
    case 'w':
        return 15;
    case 'y':
        return 11;
    case 'r':
        return 1;
    }
    return -1;
}

static int fg(int c)
{
    return c < 8 ? 30 + c : 90 + c - 8;
}

static int bg(int c)
{
    return c < 8 ? 40 + c : 100 + c - 8;
}

static void draw_penguin(int top, int left)
{
    for (int r = 0; r < PENGUIN_H; r++) {
        printf("\033[%d;%dH", top + r, left);
        for (int x = 0; x < PENGUIN_W; x++) {
            int a = ega(penguin[2 * r][x]), b = ega(penguin[2 * r + 1][x]);
            if (a == b)
                printf(a < 0 ? "\033[40m " : "\033[%d;40m█", fg(a));
            else if (b < 0)
                printf("\033[%d;40m▀", fg(a));
            else if (a < 0)
                printf("\033[%d;40m▄", fg(b));
            else if (b < 8)
                printf("\033[%d;%dm▀", fg(a), bg(b));
            else if (a < 8)
                printf("\033[%d;%dm▄", fg(b), bg(a));
            else
                printf("\033[%d;%dm▀", fg(a), bg(b));
        }
    }
    printf("\033[0;37;40m");
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s WHAT CLASS [LOGFILE] [KEYS]\n", argv[0]);
        return 2;
    }
    const char* what = argv[1];
    unsigned long cls = strtoul(argv[2], NULL, 16);
    read_logs(argc > 3 ? argv[3] : NULL);
    const char* keys = argc > 4 ? argv[4] : "Enter=Continue";

    static char joined[MAXLOG * (LINE + 1)] = "";
    for (int i = 0; i < nlogs; i++) {
        strcat(joined, logs[i]);
        strcat(joined, "\n");
    }
    uint32_t sum = crc32(joined[0] ? joined : what);
    char code[40];
    snprintf(code, sizeof(code), "%08lX.%08X", cls & 0xffffffffUL, sum);

    struct utsname u;
    uname(&u);
    char version[64];
    char edition[64];
    os_field("VERSION_ID", version, sizeof(version));
    os_field("VARIANT_ID", edition, sizeof(edition));
    char system[256];
    snprintf(system, sizeof(system), "Tiny Hat %s (%s), Linux %s %s", version, edition, u.release, u.machine);
    snprintf(facts[0], LINE, "Machine: ");
    fact_machine(facts[0]);
    snprintf(facts[1], LINE, "Graphics: ");
    fact_graphics(facts[1]);
    snprintf(facts[2], LINE, "Start: ");
    fact_start(facts[2], u.machine);
    snprintf(facts[3], LINE, "Drives: ");
    fact_drives(facts[3]);
    nfacts = 4;

    struct winsize ws = { 0 };
    int rows = 25, cols = 80;
    if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_row && ws.ws_col) {
        rows = ws.ws_row;
        cols = ws.ws_col;
    } else {
        open_screen(&rows, &cols);
    }

    if (isatty(0) && !tcgetattr(0, &saved)) {
        struct termios t = saved;
        t.c_lflag &= (tcflag_t) ~(ICANON | ECHO);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        raw = !tcsetattr(0, TCSANOW, &t);
    }
    atexit(restore);

    printf("\033[0m\033[40m\033[2J\033[?25l\033[31;40m");
    centered(3, cols, scr.small ? "Software Failure.  Press a key." : "Software Failure.   Press a key below to continue.");
    char guru[64];
    snprintf(guru, sizeof(guru), "Guru Meditation #%s", code);
    centered(4, cols, guru);
    printf("\033[0;37;40m");
    int row = 11, left = 3, side = 0;
    if (scr.small) {
        side = (int)scr.h / 2;
        printf("\033[1m");
        row = wrapped(8, 3, cols - 1, 3, what);
        printf("\033[0;37;40m");
        row = wrapped(row, 3, cols - 1, 2, system);
        left = side / scr.cw + 3;
        if (row < ((int)scr.h - side) / scr.ch + 4)
            row = ((int)scr.h - side) / scr.ch + 4;
    } else {
        printf("\033[8;3H\033[1m%s\033[0;37;40m", what);
        printf("\033[9;3H%s", system);
    }
    if (*keys)
        printf("\033[%d;%dH\033[1mKeys\033[0;37;40m", row++, left);
    char kbuf[256];
    snprintf(kbuf, sizeof(kbuf), "%s", keys);
    for (char* k = strtok(kbuf, ","); k; k = strtok(NULL, ",")) {
        char* eq = strchr(k, '=');
        if (eq) {
            *eq = '\0';
            printf("\033[%d;%dH  \033[36m%-8s\033[37m %s", row++, left, k, eq + 1);
        }
    }

    int wide = cols >= 120;
    int qrleft = wide ? cols / 2 + 2 : 3;
    int qrtop = !wide ? row + 1 : (int)strlen(what) + 4 > qrleft ? 11 : 8;
    if (!wide && scr.fd >= 0) {
        qrleft = cols * 2 / 5;
        qrtop = 12;
    }
    static char url[12288], text[4096];
    int shown = nkept < 24 ? nkept : 24, told = nfacts;
    int qrw = 0, least = scr.small ? 1 : (int)scr.h / 270 > 3 ? (int)scr.h / 270 : 3;
    if (scr.mm > 20 && (int)scr.h * 4 / (scr.mm * 10) + 1 > least)
        least = (int)scr.h * 4 / (scr.mm * 10) + 1;
    for (;;) {
        snprintf(url, sizeof(url), "%s?title=", REPO);
        char title[160];
        snprintf(title, sizeof(title), "Guru Meditation #%s: %s", code, what);
        urlenc(url, sizeof(url), title);
        strcat(url, "&body=");
        snprintf(text, sizeof(text), "%s\n", system);
        for (int i = 0; i < told; i++) {
            strcat(text, facts[i]);
            strcat(text, "\n");
        }
        for (int i = 0; i < nkept; i++)
            if (rank[i] <= shown) {
                strcat(text, "\n");
                strncat(text, ring[i], 110);
            }
        urlenc(url, sizeof(url), text);
        qrw = draw_qr(url, qrtop, qrleft, rows - 1, cols, side, least);
        if (qrw || (!shown && !told && (!side || least == 1)))
            break;
        if (!shown && !told) {
            least--;
            shown = nkept < 24 ? nkept : 24;
            told = nfacts;
        } else if (shown > 2 || (shown && !told))
            shown--;
        else if (told)
            told--;
        else
            shown = 0;
    }
    int pleft = -1, ptop = 0;
    if (side)
        ;
    else if (qrw && qrleft + qrw + 3 + PENGUIN_W <= cols - 2) {
        pleft = qrleft + qrw + 3;
        ptop = qrtop;
    } else if (wide && !qrw) {
        pleft = qrleft;
        ptop = qrtop;
    } else if (wide) {
        pleft = (cols / 2 - PENGUIN_W) / 2;
        ptop = row + 3 + nlogs;
    } else if (!wide && cols - PENGUIN_W - 2 >= 45 && (!qrw || cols - PENGUIN_W - 2 > qrleft + qrw + 1)) {
        pleft = cols - PENGUIN_W - 2;
        ptop = 11;
    }
    if (pleft > 0 && ptop + PENGUIN_H < rows)
        draw_penguin(ptop, pleft);
    if (side && nlogs) {
        printf("\033[%d;%dH\033[1mLast messages\033[0;90;40m", row + 1, left);
        for (int i = 0; i < nlogs && row + 2 + i <= rows; i++)
            printf("\033[%d;%dH%.*s", row + 2 + i, left, cols - left, logs[i]);
        printf("\033[37;40m");
    } else if (nlogs && (wide || !qrw) && row + 3 < rows) {
        int w = (wide ? cols / 2 - 2 : cols) - 4;
        if (!wide && pleft > 0)
            w = pleft - 5;
        printf("\033[%d;3H\033[1mLast messages\033[0;90;40m", row + 1);
        for (int i = 0; i < nlogs && row + 2 + i < rows; i++)
            printf("\033[%d;3H%.*s", row + 2 + i, w > 10 ? w : 10, logs[i]);
        printf("\033[37;40m");
    }
    if (side && qrw)
        printf("\033[%d;%dH\033[37;40mScan to report on GitHub", ((int)scr.h - side) / scr.ch + 2, left);
    else if (side)
        printf("\033[%d;1H\033[37;40m%s", rows, REPO);
    else if (qrw)
        printf("\033[%d;%dH\033[37;40mScan to report this on GitHub", qrtop - 1, qrleft);
    else
        printf("\033[%d;3H\033[37;40mReport it: %s", rows, REPO);
    fflush(stdout);

    int on = 1;
    for (;;) {
        border(cols, on);
        on = !on;
        int c = read_key(800);
        if (c > 0) {
            printf("\033[0m\033[2J\033[H");
            fflush(stdout);
            restore();
            raw = 0;
            if (c == '\r')
                c = '\n';
            if (c >= 'A' && c <= 'Z')
                c = c - 'A' + 'a';
            return c;
        } else if (c < 0) {
            return 1;
        }
    }
}
