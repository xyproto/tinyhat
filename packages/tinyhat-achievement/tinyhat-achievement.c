#include <errno.h>
#include <fcft/fcft.h>
#include <fcntl.h>
#include <getopt.h>
#include <png.h>
#include <pixman.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-protocol.h"

enum { Ink = 0xff1a1b26, Panel = 0xff24283b, Teal = 0xff1a9e96, Cream = 0xfffdf6e3, Mute = 0xffa9b1d6, Gold = 0xffe0af68 };
enum { IconSize = 32, Pad = 6, Gap = 7, MinText = 120, MaxText = 260, SlideMs = 260 };

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layershell;
static struct wl_output *output;
static int outh;
static struct wl_surface *surface;
static struct zwlr_layer_surface_v1 *layersurface;
static int configured, closed;

static pixman_color_t
color(uint32_t argb)
{
	return (pixman_color_t){ (argb >> 16 & 0xff) * 0x101, (argb >> 8 & 0xff) * 0x101, (argb & 0xff) * 0x101, (argb >> 24) * 0x101 };
}

static void
fill(pixman_image_t *img, uint32_t argb, int x, int y, int w, int h)
{
	pixman_color_t c = color(argb);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1, &(pixman_rectangle16_t){ x, y, w, h });
}

static size_t
utf32(const char *s, uint32_t *out, size_t max)
{
	const unsigned char *p = (const unsigned char *)s;
	size_t n = 0;
	while (*p && n < max) {
		uint32_t c = *p++;
		int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		c &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
		while (extra-- && (*p & 0xc0) == 0x80)
			c = c << 6 | (*p++ & 0x3f);
		out[n++] = c;
	}
	return n;
}

static int
textw(struct fcft_font *font, const char *s)
{
	uint32_t cps[512];
	size_t n = utf32(s, cps, 512);
	int w = 0;
	for (size_t i = 0; i < n; i++) {
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(font, cps[i], FCFT_SUBPIXEL_NONE);
		if (g)
			w += g->advance.x;
	}
	return w;
}

static void
fit(struct fcft_font *font, char *s, int maxw)
{
	size_t len = strlen(s);
	if (textw(font, s) <= maxw)
		return;
	while (len > 0) {
		do
			len--;
		while (len > 0 && ((unsigned char)s[len] & 0xc0) == 0x80);
		strcpy(s + len, "...");
		if (textw(font, s) <= maxw)
			return;
	}
}

static void
text(pixman_image_t *img, struct fcft_font *font, uint32_t argb, int x, int y, const char *s)
{
	uint32_t cps[512];
	size_t n = utf32(s, cps, 512);
	pixman_color_t c = color(argb);
	pixman_image_t *fg = pixman_image_create_solid_fill(&c);
	for (size_t i = 0; i < n; i++) {
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(font, cps[i], FCFT_SUBPIXEL_NONE);
		if (!g)
			continue;
		if (pixman_image_get_format(g->pix) == PIXMAN_a8r8g8b8)
			pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, img, 0, 0, 0, 0,
				x + g->x, y + font->ascent - g->y, g->width, g->height);
		else
			pixman_image_composite32(PIXMAN_OP_OVER, fg, g->pix, img, 0, 0, 0, 0,
				x + g->x, y + font->ascent - g->y, g->width, g->height);
		x += g->advance.x;
	}
	pixman_image_unref(fg);
}

static void
draw(pixman_image_t *img, const char *const *art, int x, int y)
{
	for (int r = 0; r < 16; r++)
		for (int c = 0; c < 16; c++)
			if (art[r][c] != '.')
				fill(img, art[r][c] == 'G' ? Gold : art[r][c] == 'W' ? 0xfffff4d0 : art[r][c] == 'I' ? Ink : Teal, x + c * 2, y + r * 2, 2, 2);
}

static void
warning(pixman_image_t *img, int x, int y)
{
	static const char *const art[] = {
		"................",
		".......GG.......",
		"......GGGG......",
		"......GGGG......",
		".....GGIIGG.....",
		".....GGIIGG.....",
		"....GGGIIGGG....",
		"....GGGIIGGG....",
		"...GGGGIIGGGG...",
		"...GGGGIIGGGG...",
		"..GGGGGGGGGGGG..",
		"..GGGGGIIGGGGG..",
		".GGGGGGIIGGGGGG.",
		".GGGGGGGGGGGGGG.",
		"................",
		"................",
	};
	draw(img, art, x, y);
}

static void
trophy(pixman_image_t *img, int x, int y)
{
	static const char *const art[] = {
		"................",
		"...GGGGGGGGGG...",
		".GGGGGGGGGGGGGG.",
		"GG.GGWGGGGGGG.GG",
		"G..GGWGGGGGGG..G",
		"G..GGWGGGGGGG..G",
		"GG.GGGGGGGGGG.GG",
		".GGGGGGGGGGGGGG.",
		"....GGGGGGGG....",
		".....GGGGGG.....",
		"......GGGG......",
		"......GGGG......",
		".....GGGGGG.....",
		"....TTTTTTTT....",
		"....TTTTTTTT....",
		"................",
	};
	draw(img, art, x, y);
}

static pixman_image_t *
loadpng(const char *path)
{
	png_image png = { .version = PNG_IMAGE_VERSION };
	uint32_t *px;
	pixman_image_t *img;
	if (!png_image_begin_read_from_file(&png, path))
		return NULL;
	png.format = PNG_FORMAT_BGRA;
	if (!(px = malloc(PNG_IMAGE_SIZE(png)))) {
		png_image_free(&png);
		return NULL;
	}
	if (!png_image_finish_read(&png, NULL, px, 0, NULL)) {
		free(px);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)png.width * png.height; i++) {
		uint32_t p = px[i], a = p >> 24;
		px[i] = a << 24 | ((p >> 16 & 0xff) * a / 255) << 16 | ((p >> 8 & 0xff) * a / 255) << 8 | (p & 0xff) * a / 255;
	}
	img = pixman_image_create_bits(PIXMAN_a8r8g8b8, png.width, png.height, px, png.width * 4);
	return img;
}

static void
registryglobal(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
	if (!strcmp(iface, wl_compositor_interface.name))
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		layershell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name) && !output)
		output = wl_registry_bind(r, name, &wl_output_interface, 1);
}

static void
registryremove(void *data, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener registrylistener = { registryglobal, registryremove };

static void
outgeometry(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub,
	const char *make, const char *model, int32_t transform)
{
}

static void
outmode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
	if (flags & WL_OUTPUT_MODE_CURRENT)
		outh = h;
}

static const struct wl_output_listener outputlistener = { .geometry = outgeometry, .mode = outmode };

static void
layerconfigure(void *data, struct zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h)
{
	zwlr_layer_surface_v1_ack_configure(s, serial);
	configured = 1;
}

static void
layerclosed(void *data, struct zwlr_layer_surface_v1 *s)
{
	closed = 1;
}

static const struct zwlr_layer_surface_v1_listener layerlistener = { layerconfigure, layerclosed };

static struct wl_buffer *
makebuffer(pixman_image_t *base, int f)
{
	int w = pixman_image_get_width(base) * f, h = pixman_image_get_height(base) * f, stride = w * 4, size = stride * h;
	char name[] = "/tinyhat-achievement-XXXXXX";
	struct wl_shm_pool *pool;
	struct wl_buffer *buf;
	pixman_image_t *dst;
	pixman_transform_t t;
	void *data;
	int fd;

	for (int i = 0; i < 32; i++) {
		snprintf(name, sizeof(name), "/tinyhat-achievement-%06x", (unsigned)(rand() & 0xffffff));
		if ((fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600)) >= 0)
			break;
	}
	if (fd < 0)
		return NULL;
	shm_unlink(name);
	if (ftruncate(fd, size) < 0 || (data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, data, stride);
	pixman_transform_init_scale(&t, pixman_int_to_fixed(1) / f, pixman_int_to_fixed(1) / f);
	pixman_image_set_transform(base, &t);
	pixman_image_set_filter(base, PIXMAN_FILTER_NEAREST, NULL, 0);
	pixman_image_composite32(PIXMAN_OP_SRC, base, NULL, dst, 0, 0, 0, 0, 0, 0, w, h);
	pixman_image_set_transform(base, NULL);
	pixman_image_unref(dst);
	pool = wl_shm_create_pool(shm, fd, size);
	buf = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	munmap(data, size);
	close(fd);
	return buf;
}

static long long
nowms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void
usage(void)
{
	fprintf(stderr, "usage: tinyhat-achievement [-w | -i IMAGE.png] [-c CAPTION] [-t SECONDS] TITLE [DESCRIPTION]\n");
	exit(2);
}

int
main(int argc, char **argv)
{
	static const char *bold[] = { "Terminus:pixelsize=12:weight=bold", "monospace:pixelsize=12:weight=bold" };
	static const char *regular[] = { "Terminus:pixelsize=12", "monospace:pixelsize=12" };
	char caption[128] = "Achievement unlocked", title[256], desc[256] = "";
	const char *icon = NULL;
	double seconds = 6;
	struct fcft_font *fb, *fr;
	pixman_image_t *base, *pic = NULL;
	struct wl_buffer *buf;
	struct wl_region *empty;
	int opt, tw, w, h, f, x, y, lh;
	long long start, hold, end;
	int last = 1, warn = 0;

	while ((opt = getopt(argc, argv, "wi:c:t:h")) != -1) {
		switch (opt) {
		case 'w': warn = 1; break;
		case 'i': icon = optarg; break;
		case 'c': snprintf(caption, sizeof(caption), "%s", optarg); break;
		case 't': seconds = atof(optarg); break;
		default: usage();
		}
	}
	if (optind >= argc || argc - optind > 2 || seconds <= 0)
		usage();
	snprintf(title, sizeof(title), "%s", argv[optind]);
	if (optind + 1 < argc)
		snprintf(desc, sizeof(desc), "%s", argv[optind + 1]);
	if (icon && !(pic = loadpng(icon)))
		fprintf(stderr, "tinyhat-achievement: could not load %s\n", icon);

	fcft_init(FCFT_LOG_COLORIZE_NEVER, false, FCFT_LOG_CLASS_ERROR);
	if (!(fb = fcft_from_name(2, bold, NULL)) || !(fr = fcft_from_name(2, regular, NULL))) {
		fprintf(stderr, "tinyhat-achievement: no font\n");
		return 1;
	}
	fit(fr, caption, MaxText);
	fit(fb, title, MaxText);
	fit(fr, desc, MaxText);
	tw = textw(fb, title);
	tw = tw > textw(fr, caption) ? tw : textw(fr, caption);
	tw = tw > textw(fr, desc) ? tw : textw(fr, desc);
	tw = tw < MinText ? MinText : tw;
	lh = fb->height > fr->height ? fb->height : fr->height;
	w = 2 + Pad + IconSize + 4 + Gap + tw + Pad + 2;
	h = 2 + Pad + (IconSize + 4 > 3 * lh + 2 ? IconSize + 4 : 3 * lh + 2) + Pad + 2;

	base = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, w * 4);
	fill(base, Ink, 1, 0, w - 2, h);
	fill(base, Ink, 0, 1, w, h - 2);
	fill(base, Teal, 1, 1, w - 2, h - 2);
	fill(base, Panel, 2, 2, w - 4, h - 4);
	fill(base, Ink, 2, h - 4, w - 4, 2);
	x = 2 + Pad;
	y = (h - IconSize - 4) / 2;
	fill(base, Teal, x, y, IconSize + 4, IconSize + 4);
	fill(base, Ink, x + 1, y + 1, IconSize + 2, IconSize + 2);
	if (pic) {
		pixman_transform_t t;
		int pw = pixman_image_get_width(pic), ph = pixman_image_get_height(pic);
		pixman_transform_init_scale(&t, pixman_int_to_fixed(pw) / IconSize, pixman_int_to_fixed(ph) / IconSize);
		pixman_image_set_transform(pic, &t);
		pixman_image_set_filter(pic, pw >= 2 * IconSize ? PIXMAN_FILTER_GOOD : PIXMAN_FILTER_NEAREST, NULL, 0);
		pixman_image_composite32(PIXMAN_OP_OVER, pic, NULL, base, 0, 0, 0, 0, x + 2, y + 2, IconSize, IconSize);
	} else if (warn) {
		warning(base, x + 2, y + 2);
	} else {
		trophy(base, x + 2, y + 2);
	}
	x += IconSize + 4 + Gap;
	y = (h - 3 * lh - 2) / 2;
	text(base, fr, Teal, x, y, caption);
	text(base, fb, Cream, x, y + lh + 1, title);
	text(base, fr, Mute, x, y + 2 * lh + 2, desc);

	if (!(display = wl_display_connect(NULL))) {
		fprintf(stderr, "tinyhat-achievement: no Wayland display\n");
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registrylistener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !layershell) {
		fprintf(stderr, "tinyhat-achievement: the compositor lacks layer shell\n");
		return 1;
	}
	if (output) {
		wl_output_add_listener(output, &outputlistener, NULL);
		wl_display_roundtrip(display);
	}
	f = outh >= 1400 ? 3 : outh >= 600 || !outh ? 2 : 1;

	surface = wl_compositor_create_surface(compositor);
	empty = wl_compositor_create_region(compositor);
	wl_surface_set_input_region(surface, empty);
	wl_region_destroy(empty);
	layersurface = zwlr_layer_shell_v1_get_layer_surface(layershell, surface, NULL,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "tinyhat-achievement");
	zwlr_layer_surface_v1_add_listener(layersurface, &layerlistener, NULL);
	zwlr_layer_surface_v1_set_size(layersurface, w * f, h * f);
	zwlr_layer_surface_v1_set_anchor(layersurface, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_margin(layersurface, 0, 8 * f, -h * f, 0);
	zwlr_layer_surface_v1_set_keyboard_interactivity(layersurface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	wl_surface_commit(surface);
	while (!configured && !closed && wl_display_dispatch(display) != -1)
		;
	if (closed || !(buf = makebuffer(base, f)))
		return 1;
	wl_surface_attach(surface, buf, 0, 0);

	start = nowms();
	hold = start + SlideMs + (long long)(seconds * 1000);
	end = hold + SlideMs;
	for (long long now = start; now < end && !closed; now = nowms()) {
		struct pollfd pfd = { wl_display_get_fd(display), POLLIN, 0 };
		double p = now < start + SlideMs ? (double)(now - start) / SlideMs : now < hold ? 1 : 1 - (double)(now - hold) / SlideMs;
		double e = 1 - (1 - p) * (1 - p) * (1 - p);
		int margin = (int)(-h * f + e * (h * f + 8 * f));
		if (margin != last) {
			zwlr_layer_surface_v1_set_margin(layersurface, 0, 8 * f, margin, 0);
			wl_surface_damage(surface, 0, 0, w * f, h * f);
			wl_surface_commit(surface);
			wl_display_flush(display);
			last = margin;
		}
		if (poll(&pfd, 1, now < start + SlideMs || now >= hold ? 16 : 100) > 0)
			wl_display_dispatch(display);
		else
			wl_display_dispatch_pending(display);
	}
	zwlr_layer_surface_v1_destroy(layersurface);
	wl_surface_destroy(surface);
	wl_buffer_destroy(buf);
	wl_display_roundtrip(display);
	wl_display_disconnect(display);
	fcft_destroy(fb);
	fcft_destroy(fr);
	fcft_fini();
	return 0;
}
