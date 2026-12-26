// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in Wine.
#include <math.h>
#include <windows.h>

enum { W = 400, H = 250, TW = 2 * W, TH = 2 * H, SINES = 4096, RINGS = 28, SIDES = 14 };

static unsigned int pixels[W * H], palette[64][64];
static int depth_table[TW * TH];
static unsigned short angle_table[TW * TH], fog_table[TW * TH], glow_table[TW * TH];
static short warp[SINES];
static unsigned char ring_level[SINES], swirl_level[SINES];
static float sines[SINES], ring_cos[RINGS], ring_sin[RINGS], side_cos[SIDES], side_sin[SIDES];
static BITMAPINFO info;
static DWORD start;
static int step = 1, width = W, height = H;

static float wave(float turns)
{
	return sines[(int)(turns * SINES) & (SINES - 1)];
}

static unsigned int rgb(float r, float g, float b)
{
	return (unsigned int)min(r, 255.0f) << 16 | (unsigned int)min(g, 255.0f) << 8 | (unsigned int)min(b, 255.0f);
}

static unsigned int fade(unsigned int color, unsigned int amount)
{
	return ((color & 0xff00ff) * amount >> 8 & 0xff00ff) | ((color & 0x00ff00) * amount >> 8 & 0x00ff00);
}

static unsigned int add(unsigned int a, unsigned int b)
{
	unsigned int rb = (a & 0xff00ff) + (b & 0xff00ff), g = (a & 0x00ff00) + (b & 0x00ff00);
	unsigned int over_rb = rb & 0x1000100, over_g = g & 0x10000;
	rb |= over_rb - (over_rb >> 8);
	g |= over_g - (over_g >> 8);
	return (rb & 0xff00ff) | (g & 0x00ff00);
}

static void set_tables(int x, int y, float d, float angle)
{
	int i = y * TW + x;
	if (x >= TW || y >= TH)
		return;
	depth_table[i] = (int)(40.0f * SINES / d);
	angle_table[i] = (unsigned short)(angle * SINES);
	fog_table[i] = (unsigned short)(256.0f * d / (d + 60.0f));
	glow_table[i] = (unsigned short)(256.0f / (1.0f + d * d / 900.0f));
}

static void make_tables(void)
{
	for (int i = 0; i < SINES; i++) {
		float s = (float)sin(i * 6.283185307 / SINES), level = 0.5f + 0.5f * s;
		sines[i] = s;
		warp[i] = (short)(0.12f * SINES * s);
		swirl_level[i] = (unsigned char)(63.0f * level * level * level);
		level *= level;
		level *= level;
		ring_level[i] = (unsigned char)(63.0f * level * level);
	}
	for (int i = 0; i < 64; i++) {
		for (int j = 0; j < 64; j++) {
			float ring = i / 63.0f, swirl = j / 63.0f;
			palette[i][j] = rgb(40.0f + 230.0f * ring + 150.0f * swirl, 10.0f + 170.0f * ring + 40.0f * swirl, 70.0f + 40.0f * ring + 200.0f * swirl);
		}
	}
	for (int i = 0; i < RINGS; i++) {
		ring_cos[i] = wave((float)i / RINGS + 0.25f);
		ring_sin[i] = wave((float)i / RINGS);
	}
	for (int i = 0; i < SIDES; i++) {
		side_cos[i] = wave((float)i / SIDES + 0.25f);
		side_sin[i] = wave((float)i / SIDES);
	}
	for (int y = 0; y <= H; y++) {
		for (int x = 0; x <= W; x++) {
			float d = sqrtf((float)(x * x + y * y)) + 1.0f, angle = atan2f((float)y, (float)x) / 6.283185307f;
			set_tables(W + x, H + y, d, angle + 0.5f);
			set_tables(W - x, H + y, d, 1.0f - angle);
			set_tables(W + x, H - y, d, 0.5f - angle);
			set_tables(W - x, H - y, d, angle);
		}
	}
}

static void draw_tunnel(float time)
{
	int cx = W / 2 + (int)(W * 0.22f * wave(time * 0.11f)), cy = H / 2 + (int)(H * 0.22f * wave(time * 0.07f + 0.25f));
	int depth_shift = (int)(time * 0.9f * SINES), warp_shift = (int)(time * 0.1f * SINES), swirl_shift = (int)(time * 0.2f * SINES);
	unsigned int glow_color = rgb(255.0f, 220.0f, 160.0f);
	for (int y = 0; y < height; y++) {
		unsigned int *row = pixels + y * width;
		int i = (y * step + cy) * TW + cx;
		for (int x = 0; x < width; x++, i += step) {
			int depth = depth_table[i] + depth_shift;
			int angle = angle_table[i] + warp[((depth >> 2) + warp_shift) & (SINES - 1)];
			int ring = ring_level[(depth >> 1) & (SINES - 1)];
			int swirl = swirl_level[(angle * 6 + (depth * 45 >> 7) - swirl_shift) & (SINES - 1)];
			unsigned int color = fade(palette[ring][swirl], fog_table[i]);
			row[x] = glow_table[i] ? add(color, fade(glow_color, glow_table[i])) : color;
		}
	}
}

static void add_pixel(int x, int y, unsigned int color, unsigned int amount)
{
	if (x >= 0 && y >= 0 && x < width && y < height)
		pixels[y * width + x] = add(pixels[y * width + x], fade(color, amount));
}

static void line(float x0, float y0, float x1, float y1, float a, unsigned int color)
{
	int steep = fabsf(y1 - y0) > fabsf(x1 - x0);
	float t;
	if (a <= 0.0f)
		return;
	color = fade(color, (unsigned int)(min(a, 1.0f) * 256.0f));
	if (steep) {
		t = x0, x0 = y0, y0 = t;
		t = x1, x1 = y1, y1 = t;
	}
	if (x0 > x1) {
		t = x0, x0 = x1, x1 = t;
		t = y0, y0 = y1, y1 = t;
	}
	int first = (int)ceilf(x0), last = (int)floorf(x1);
	float dx = x1 - x0, gradient = dx == 0.0f ? 1.0f : (y1 - y0) / dx;
	int slope = (int)(gradient * 65536.0f), y = (int)((y0 + gradient * (first - x0)) * 65536.0f);
	for (int x = first; x <= last; x++, y += slope) {
		int iy = y >> 16;
		unsigned int f = (unsigned int)y >> 8 & 255;
		add_pixel(steep ? iy : x, steep ? x : iy, color, 256 - f);
		add_pixel(steep ? iy + 1 : x, steep ? x : iy + 1, color, f);
	}
}

static void draw_torus(float time)
{
	static float sx[RINGS][SIDES], sy[RINGS][SIDES], sz[RINGS][SIDES];
	float ax = time * 0.7f, ay = time * 0.45f, az = time * 0.3f;
	float cax = (float)cos(ax), sax = (float)sin(ax), cay = (float)cos(ay), say = (float)sin(ay), caz = (float)cos(az), saz = (float)sin(az);
	unsigned int gold = rgb(255.0f, 210.0f, 120.0f), blue = rgb(140.0f, 220.0f, 255.0f);
	for (int i = 0; i < RINGS; i++) {
		for (int j = 0; j < SIDES; j++) {
			float radius = 1.0f + 0.42f * side_cos[j];
			float x = radius * ring_cos[i], y = radius * ring_sin[i], z = 0.42f * side_sin[j];
			float y1 = y * cax - z * sax, z1 = y * sax + z * cax;
			float x2 = x * cay + z1 * say, z2 = -x * say + z1 * cay;
			float x3 = x2 * caz - y1 * saz, y3 = x2 * saz + y1 * caz;
			float zz = z2 + 3.6f, scale = height * 0.9f / zz;
			sx[i][j] = width / 2.0f + x3 * scale;
			sy[i][j] = height / 2.0f + y3 * scale;
			sz[i][j] = zz;
		}
	}
	for (int i = 0; i < RINGS; i++) {
		for (int j = 0; j < SIDES; j++) {
			int i2 = (i + 1) % RINGS, j2 = (j + 1) % SIDES;
			float near1 = 1.6f - (sz[i][j] + sz[i2][j]) * 0.18f, near2 = 1.6f - (sz[i][j] + sz[i][j2]) * 0.18f;
			line(sx[i][j], sy[i][j], sx[i2][j], sy[i2][j], near1, gold);
			line(sx[i][j], sy[i][j], sx[i][j2], sy[i][j2], near2 * 0.7f, blue);
		}
	}
}

static void draw(void)
{
	static int slow;
	DWORD before = GetTickCount();
	float time = (before - start) / 1000.0f;
	draw_tunnel(time);
	draw_torus(time);
	slow = GetTickCount() - before > 60 ? slow + 1 : 0;
	if (slow == 3 && step < 4) {
		slow = 0;
		step *= 2;
		width = W / step;
		height = H / step;
		info.bmiHeader.biWidth = width;
		info.bmiHeader.biHeight = -height;
		draw_tunnel(time);
		draw_torus(time);
	}
}

static void toggle_fullscreen(HWND hwnd)
{
	static WINDOWPLACEMENT windowed = { sizeof(WINDOWPLACEMENT) };
	LONG style = GetWindowLongA(hwnd, GWL_STYLE);
	if (style & WS_OVERLAPPEDWINDOW) {
		MONITORINFO mi = { sizeof(mi) };
		if (GetWindowPlacement(hwnd, &windowed) && GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
			SetWindowLongA(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
			SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
				mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		}
	} else {
		SetWindowLongA(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
		SetWindowPlacement(hwnd, &windowed);
		SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
	}
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
	switch (msg) {
	case WM_TIMER:
		draw();
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		RECT r;
		HDC dc = BeginPaint(hwnd, &ps);
		GetClientRect(hwnd, &r);
		SetStretchBltMode(dc, HALFTONE);
		StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, width, height, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_KEYDOWN:
		if (wparam == VK_ESCAPE)
			DestroyWindow(hwnd);
		return 0;
	case WM_SYSKEYDOWN:
		if (wparam == VK_RETURN && (lparam & (1 << 29))) {
			toggle_fullscreen(hwnd);
			return 0;
		}
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wparam, lparam);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR cmdline, int show)
{
	(void)previous;
	(void)cmdline;
	make_tables();
	start = GetTickCount();
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = W;
	info.bmiHeader.biHeight = -H;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	draw();
	WNDCLASSA wc = { 0 };
	wc.lpfnWndProc = window_proc;
	wc.hInstance = instance;
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	wc.lpszClassName = "TinyHatMagicTunnel";
	RegisterClassA(&wc);
	HWND hwnd = CreateWindowA("TinyHatMagicTunnel", "Magic Torus", WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT, CW_USEDEFAULT, 800, 500, NULL, NULL, instance, NULL);
	ShowWindow(hwnd, show);
	SetTimer(hwnd, 1, 16, NULL);
	MSG msg;
	while (GetMessageA(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
	return (int)msg.wParam;
}
