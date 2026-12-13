#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#include <SDL3/SDL.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include "pc.h"
#include "osd/osd.h"

uint32_t get_uticks()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint32_t) ts.tv_sec * 1000000 + (uint32_t) ts.tv_nsec / 1000);
}

void *bigmalloc(size_t size)
{
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? NULL : p;
}

int load_rom(void *phys_mem, const char *file, uword addr, int backward)
{
	FILE *fp = fopen(file, "rb");
	if (!fp) {
		fprintf(stderr, "tiny386: %s: %s\n", file, strerror(errno));
		exit(1);
	}
	fseek(fp, 0, SEEK_END);
	long len = ftell(fp);
	rewind(fp);
	size_t n = fread((char *) phys_mem + (backward ? addr - len : addr), 1, len, fp);
	fclose(fp);
	if (n != (size_t) len) {
		fprintf(stderr, "tiny386: %s: short read\n", file);
		exit(1);
	}
	return len;
}

typedef struct {
	int width, height;
	uint32_t *fb;
	SDL_Window *window;
	SDL_Renderer *renderer;
	SDL_Texture *texture;
	PC *pc;
	OSD *osd;
	bool osd_enabled;
	bool dirty;
	bool grabbed;
} Console;

#define KEYCODE_MAX 127
static uint8_t key_pressed[KEYCODE_MAX + 1];

static const uint8_t scancode_to_linux[SDL_SCANCODE_COUNT] = {
	[SDL_SCANCODE_A] = 30, [SDL_SCANCODE_B] = 48, [SDL_SCANCODE_C] = 46,
	[SDL_SCANCODE_D] = 32, [SDL_SCANCODE_E] = 18, [SDL_SCANCODE_F] = 33,
	[SDL_SCANCODE_G] = 34, [SDL_SCANCODE_H] = 35, [SDL_SCANCODE_I] = 23,
	[SDL_SCANCODE_J] = 36, [SDL_SCANCODE_K] = 37, [SDL_SCANCODE_L] = 38,
	[SDL_SCANCODE_M] = 50, [SDL_SCANCODE_N] = 49, [SDL_SCANCODE_O] = 24,
	[SDL_SCANCODE_P] = 25, [SDL_SCANCODE_Q] = 16, [SDL_SCANCODE_R] = 19,
	[SDL_SCANCODE_S] = 31, [SDL_SCANCODE_T] = 20, [SDL_SCANCODE_U] = 22,
	[SDL_SCANCODE_V] = 47, [SDL_SCANCODE_W] = 17, [SDL_SCANCODE_X] = 45,
	[SDL_SCANCODE_Y] = 21, [SDL_SCANCODE_Z] = 44,
	[SDL_SCANCODE_1] = 2, [SDL_SCANCODE_2] = 3, [SDL_SCANCODE_3] = 4,
	[SDL_SCANCODE_4] = 5, [SDL_SCANCODE_5] = 6, [SDL_SCANCODE_6] = 7,
	[SDL_SCANCODE_7] = 8, [SDL_SCANCODE_8] = 9, [SDL_SCANCODE_9] = 10,
	[SDL_SCANCODE_0] = 11,
	[SDL_SCANCODE_RETURN] = 28, [SDL_SCANCODE_ESCAPE] = 1,
	[SDL_SCANCODE_BACKSPACE] = 14, [SDL_SCANCODE_TAB] = 15,
	[SDL_SCANCODE_SPACE] = 57, [SDL_SCANCODE_MINUS] = 12,
	[SDL_SCANCODE_EQUALS] = 13, [SDL_SCANCODE_LEFTBRACKET] = 26,
	[SDL_SCANCODE_RIGHTBRACKET] = 27, [SDL_SCANCODE_BACKSLASH] = 43,
	[SDL_SCANCODE_NONUSHASH] = 43, [SDL_SCANCODE_SEMICOLON] = 39,
	[SDL_SCANCODE_APOSTROPHE] = 40, [SDL_SCANCODE_GRAVE] = 41,
	[SDL_SCANCODE_COMMA] = 51, [SDL_SCANCODE_PERIOD] = 52,
	[SDL_SCANCODE_SLASH] = 53, [SDL_SCANCODE_CAPSLOCK] = 58,
	[SDL_SCANCODE_F1] = 59, [SDL_SCANCODE_F2] = 60, [SDL_SCANCODE_F3] = 61,
	[SDL_SCANCODE_F4] = 62, [SDL_SCANCODE_F5] = 63, [SDL_SCANCODE_F6] = 64,
	[SDL_SCANCODE_F7] = 65, [SDL_SCANCODE_F8] = 66, [SDL_SCANCODE_F9] = 67,
	[SDL_SCANCODE_F10] = 68, [SDL_SCANCODE_F11] = 87, [SDL_SCANCODE_F12] = 88,
	[SDL_SCANCODE_PRINTSCREEN] = 99, [SDL_SCANCODE_SCROLLLOCK] = 70,
	[SDL_SCANCODE_PAUSE] = 119, [SDL_SCANCODE_INSERT] = 110,
	[SDL_SCANCODE_HOME] = 102, [SDL_SCANCODE_PAGEUP] = 104,
	[SDL_SCANCODE_DELETE] = 111, [SDL_SCANCODE_END] = 107,
	[SDL_SCANCODE_PAGEDOWN] = 109, [SDL_SCANCODE_RIGHT] = 106,
	[SDL_SCANCODE_LEFT] = 105, [SDL_SCANCODE_DOWN] = 108,
	[SDL_SCANCODE_UP] = 103, [SDL_SCANCODE_NUMLOCKCLEAR] = 69,
	[SDL_SCANCODE_KP_DIVIDE] = 98, [SDL_SCANCODE_KP_MULTIPLY] = 55,
	[SDL_SCANCODE_KP_MINUS] = 74, [SDL_SCANCODE_KP_PLUS] = 78,
	[SDL_SCANCODE_KP_ENTER] = 96, [SDL_SCANCODE_KP_1] = 79,
	[SDL_SCANCODE_KP_2] = 80, [SDL_SCANCODE_KP_3] = 81,
	[SDL_SCANCODE_KP_4] = 75, [SDL_SCANCODE_KP_5] = 76,
	[SDL_SCANCODE_KP_6] = 77, [SDL_SCANCODE_KP_7] = 71,
	[SDL_SCANCODE_KP_8] = 72, [SDL_SCANCODE_KP_9] = 73,
	[SDL_SCANCODE_KP_0] = 82, [SDL_SCANCODE_KP_PERIOD] = 83,
	[SDL_SCANCODE_NONUSBACKSLASH] = 86, [SDL_SCANCODE_APPLICATION] = 127,
	[SDL_SCANCODE_LCTRL] = 29, [SDL_SCANCODE_LSHIFT] = 42,
	[SDL_SCANCODE_LALT] = 56, [SDL_SCANCODE_LGUI] = 125,
	[SDL_SCANCODE_RCTRL] = 97, [SDL_SCANCODE_RSHIFT] = 54,
	[SDL_SCANCODE_RALT] = 100, [SDL_SCANCODE_RGUI] = 126,
};

void console_send_kbd(void *opaque, int keypress, int keycode)
{
	Console *s = opaque;
	ps2_put_keycode(s->pc->kbd, keypress, keycode);
}

static void release_keys(Console *s)
{
	for (int i = 1; i <= KEYCODE_MAX; i++) {
		if (key_pressed[i]) {
			ps2_put_keycode(s->pc->kbd, 0, i);
			key_pressed[i] = 0;
		}
	}
}

static void set_grab(Console *s, bool on)
{
	s->grabbed = on;
	SDL_SetWindowRelativeMouseMode(s->window, on);
}

static void redraw(void *opaque, int x, int y, int w, int h)
{
	Console *s = opaque;
	s->dirty = true;
}

static void present(Console *s)
{
	int aw, ah;
	vga_get_area(s->pc->vga, &aw, &ah);
	if (aw <= 0 || ah <= 0 || aw > s->width || ah > s->height) {
		aw = s->width;
		ah = s->height;
	}
	if (s->osd_enabled) {
		osd_render(s->osd, (uint8_t *) s->fb, s->width, s->height, s->width * 4);
		aw = s->width;
		ah = s->height;
	}
	SDL_UpdateTexture(s->texture, NULL, s->fb, s->width * 4);
	int ow, oh;
	SDL_GetCurrentRenderOutputSize(s->renderer, &ow, &oh);
	float dw = ow, dh = ow * 3.0f / 4.0f;
	if (dh > oh) {
		dh = oh;
		dw = oh * 4.0f / 3.0f;
	}
	SDL_FRect src = { (s->width - aw) / 2, (s->height - ah) / 2, aw, ah };
	SDL_FRect dst = { (ow - dw) / 2, (oh - dh) / 2, dw, dh };
	SDL_SetRenderDrawColor(s->renderer, 0, 0, 0, 255);
	SDL_RenderClear(s->renderer);
	SDL_RenderTexture(s->renderer, s->texture, &src, &dst);
	SDL_RenderPresent(s->renderer);
	s->dirty = false;
}

static void handle_key(Console *s, const SDL_KeyboardEvent *ev)
{
	if (ev->repeat && !s->osd_enabled)
		return;
	int keycode = ev->scancode < SDL_SCANCODE_COUNT ? scancode_to_linux[ev->scancode] : 0;
	if (!keycode)
		return;
	if (ev->down && key_pressed[29]) {
		if (keycode == 26) {
			s->osd_enabled = !s->osd_enabled;
			osd_attach_emulink(s->osd, s->pc->emulink);
			osd_attach_ide(s->osd, s->pc->ide, s->pc->ide2);
			s->pc->full_update = s->osd_enabled ? 1 : 2;
			return;
		}
		if (keycode == 27) {
			set_grab(s, !s->grabbed);
			return;
		}
	}
	if (keycode <= KEYCODE_MAX)
		key_pressed[keycode] = ev->down;
	if (s->osd_enabled)
		osd_handle_key(s->osd, keycode, ev->down);
	else
		ps2_put_keycode(s->pc->kbd, ev->down, keycode);
}

static int mouse_buttons(SDL_MouseButtonFlags state)
{
	int b = 0;
	if (state & SDL_BUTTON_LMASK)
		b |= 1;
	if (state & SDL_BUTTON_RMASK)
		b |= 2;
	if (state & SDL_BUTTON_MMASK)
		b |= 4;
	return b;
}

static void osd_point(Console *s, float wx, float wy, int *x, int *y)
{
	float rx, ry;
	SDL_RenderCoordinatesFromWindow(s->renderer, wx, wy, &rx, &ry);
	int ow, oh;
	SDL_GetCurrentRenderOutputSize(s->renderer, &ow, &oh);
	float dw = ow, dh = ow * 3.0f / 4.0f;
	if (dh > oh) {
		dh = oh;
		dw = oh * 4.0f / 3.0f;
	}
	*x = (rx - (ow - dw) / 2) * s->width / dw;
	*y = (ry - (oh - dh) / 2) * s->height / dh;
}

static volatile sig_atomic_t running = 1;

static void on_signal(int sig)
{
	running = 0;
}

static void poll_events(Console *s)
{
	SDL_Event ev;
	int x, y;
	while (SDL_PollEvent(&ev)) {
		switch (ev.type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			handle_key(s, &ev.key);
			break;
		case SDL_EVENT_MOUSE_MOTION:
			if (s->osd_enabled) {
				osd_point(s, ev.motion.x, ev.motion.y, &x, &y);
				osd_handle_mouse_motion(s->osd, x, y);
			} else if (s->grabbed) {
				ps2_mouse_event(s->pc->mouse, ev.motion.xrel, ev.motion.yrel, 0, mouse_buttons(ev.motion.state));
			}
			break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			if (s->osd_enabled) {
				osd_point(s, ev.button.x, ev.button.y, &x, &y);
				osd_handle_mouse_button(s->osd, x, y, ev.button.down, 1);
			} else if (!s->grabbed) {
				if (ev.button.down)
					set_grab(s, true);
			} else {
				ps2_mouse_event(s->pc->mouse, 0, 0, 0, mouse_buttons(SDL_GetMouseState(NULL, NULL)));
			}
			break;
		case SDL_EVENT_MOUSE_WHEEL:
			if (s->grabbed && !s->osd_enabled && ev.wheel.integer_y)
				ps2_mouse_event(s->pc->mouse, 0, 0, -ev.wheel.integer_y, mouse_buttons(SDL_GetMouseState(NULL, NULL)));
			break;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			release_keys(s);
			if (s->grabbed)
				set_grab(s, false);
			break;
		case SDL_EVENT_WINDOW_EXPOSED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			s->dirty = true;
			break;
		case SDL_EVENT_QUIT:
			running = 0;
			break;
		}
	}
}

static struct pw_thread_loop *audio_loop;
static struct pw_stream *audio_stream;

static void audio_process(void *data)
{
	PC *pc = data;
	struct pw_buffer *b = pw_stream_dequeue_buffer(audio_stream);
	if (!b)
		return;
	struct spa_data *d = &b->buffer->datas[0];
	if (d->data) {
		uint32_t frames = d->maxsize / 4;
		if (b->requested && b->requested < frames)
			frames = b->requested;
		uint8_t *p = d->data;
		memset(p, 0, frames * 4);
		for (uint32_t done = 0; done < frames;) {
			uint32_t n = frames - done < 1024 ? frames - done : 1024;
			mixer_callback(pc, p + done * 4, n * 4);
			done += n;
		}
		d->chunk->offset = 0;
		d->chunk->stride = 4;
		d->chunk->size = frames * 4;
	}
	pw_stream_queue_buffer(audio_stream, b);
}

static const struct pw_stream_events audio_events = {
	PW_VERSION_STREAM_EVENTS,
	.process = audio_process,
};

static void audio_start(PC *pc)
{
	pw_init(NULL, NULL);
	audio_loop = pw_thread_loop_new("tiny386", NULL);
	if (!audio_loop)
		return;
	audio_stream = pw_stream_new_simple(pw_thread_loop_get_loop(audio_loop), "tiny386",
		pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
				  PW_KEY_MEDIA_ROLE, "Game", PW_KEY_NODE_LATENCY, "512/44100",
				  PW_KEY_APP_NAME, "tiny386", NULL),
		&audio_events, pc);
	if (!audio_stream)
		return;
	uint8_t buf[1024];
	struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
	const struct spa_pod *params[1];
	params[0] = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat,
		&SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_S16, .channels = 2, .rate = 44100,
					 .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR }));
	if (pw_stream_connect(audio_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
			      PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS,
			      params, 1) < 0)
		return;
	pw_thread_loop_start(audio_loop);
}

static void audio_stop(void)
{
	if (audio_loop)
		pw_thread_loop_stop(audio_loop);
	if (audio_stream)
		pw_stream_destroy(audio_stream);
	if (audio_loop)
		pw_thread_loop_destroy(audio_loop);
	audio_stream = NULL;
	audio_loop = NULL;
}

static void usage(const char *argv0)
{
	fprintf(stderr, "Usage: %s [-fullscreen] [-nosound] inifile\n", argv0);
}

int main(int argc, char *argv[])
{
	PCConfig conf;
	memset(&conf, 0, sizeof(conf));
	conf.mem_size = 8 * 1024 * 1024;
	conf.vga_mem_size = 256 * 1024;
	conf.width = 720;
	conf.height = 480;
	conf.cpu_gen = 4;
	conf.fpu = 0;

	bool fullscreen = false, sound = true;
	if (argc < 2) {
		usage(argv[0]);
		return 1;
	}
	for (int i = 1; i < argc - 1; i++) {
		if (!strcmp(argv[i], "-fullscreen")) {
			fullscreen = true;
		} else if (!strcmp(argv[i], "-nosound")) {
			sound = false;
		} else {
			usage(argv[0]);
			return 1;
		}
	}
	const char *ini = argv[argc - 1];
	ne2000_set_config_file(ini);
	int err = ini_parse(ini, parse_conf_ini, &conf);
	if (err) {
		fprintf(stderr, "tiny386: %s: error %d\n", ini, err);
		return 1;
	}

	SDL_SetAppMetadata("tiny386", NULL, "tiny386");
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "tiny386: %s\n", SDL_GetError());
		return 1;
	}
	Console *s = calloc(1, sizeof(Console));
	s->width = conf.width;
	s->height = conf.height;
	s->fb = bigmalloc(s->width * s->height * 4);
	s->osd = osd_init();
	if (!s->fb || !SDL_CreateWindowAndRenderer("tiny386", s->width * 4 / 3 >= 960 ? s->width : 960,
						   720, SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0),
						   &s->window, &s->renderer)) {
		fprintf(stderr, "tiny386: %s\n", SDL_GetError());
		return 1;
	}
	SDL_SetRenderVSync(s->renderer, 0);
	s->texture = SDL_CreateTexture(s->renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, s->width, s->height);
	if (!s->texture) {
		fprintf(stderr, "tiny386: %s\n", SDL_GetError());
		return 1;
	}
	SDL_SetTextureScaleMode(s->texture, SDL_SCALEMODE_PIXELART);
	osd_attach_console(s->osd, s);

	PC *pc = pc_new(redraw, s, (u8 *) s->fb, &conf);
	s->pc = pc;
	if (sound)
		audio_start(pc);
	load_bios_and_reset(pc);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	pc->boot_start_time = get_uticks();
	uint32_t last_poll = 0, last_frame = 0;
	while (running && pc->shutdown_state != 8) {
		pc_step(pc);
		pc_vga_step(pc);
		uint32_t now = get_uticks();
		if (now - last_poll >= 2000) {
			last_poll = now;
			poll_events(s);
			if (s->dirty && now - last_frame >= 16000) {
				last_frame = now;
				present(s);
			}
		}
	}
	audio_stop();
	SDL_Quit();
	return 0;
}
