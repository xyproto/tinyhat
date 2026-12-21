// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in Wine.
#include <math.h>
#include <windows.h>

enum { W = 400, H = 250, TW = 2 * W, TH = 2 * H, SINES = 4096 };

static unsigned int pixels[W * H];
static float depth_table[TW * TH], angle_table[TW * TH], dist_table[TW * TH];
static float sines[SINES];
static BITMAPINFO info;
static DWORD start;

static float wave(float turns)
{
	return sines[(int)(turns * SINES) & (SINES - 1)];
}

static void make_tables(void)
{
	for (int i = 0; i < SINES; i++)
		sines[i] = (float)sin(i * 6.283185307 / SINES);
	for (int y = 0; y < TH; y++) {
		for (int x = 0; x < TW; x++) {
			float dx = x - TW / 2.0f, dy = y - TH / 2.0f;
			float d = (float)sqrt(dx * dx + dy * dy) + 1.0f;
			int i = y * TW + x;
			depth_table[i] = 40.0f / d;
			angle_table[i] = (float)(atan2(dy, dx) / 6.283185307 + 0.5);
			dist_table[i] = d;
		}
	}
}

static unsigned char clamp255(float v)
{
	return v <= 0.0f ? 0 : v >= 255.0f ? 255 : (unsigned char)v;
}

static void draw_tunnel(float time)
{
	int cx = W / 2 + (int)(W * 0.22f * wave(time * 0.11f)), cy = H / 2 + (int)(H * 0.22f * wave(time * 0.07f + 0.25f));
	for (int y = 0; y < H; y++) {
		unsigned int *row = pixels + y * W;
		for (int x = 0; x < W; x++) {
			int i = (y + cy) * TW + x + cx;
			float depth = depth_table[i] + time * 0.9f;
			float u = angle_table[i] + 0.12f * wave(depth * 0.25f + time * 0.1f);
			float ring = 0.5f + 0.5f * wave(depth * 0.5f);
			ring *= ring;
			ring *= ring;
			ring *= ring;
			float swirl = 0.5f + 0.5f * wave(u * 6.0f + depth * 0.35f - time * 0.2f);
			swirl *= swirl * swirl;
			float fog = dist_table[i] / (dist_table[i] + 60.0f);
			float glow = 1.0f / (1.0f + dist_table[i] * dist_table[i] / 900.0f);
			float r = (40.0f + 230.0f * ring + 150.0f * swirl) * fog + 255.0f * glow;
			float g = (10.0f + 170.0f * ring + 40.0f * swirl) * fog + 220.0f * glow;
			float b = (70.0f + 40.0f * ring + 200.0f * swirl) * fog + 160.0f * glow;
			row[x] = (unsigned int)clamp255(r) << 16 | (unsigned int)clamp255(g) << 8 | clamp255(b);
		}
	}
}

static void add_pixel(int x, int y, float a, float r, float g, float b)
{
	if (x < 0 || y < 0 || x >= W || y >= H || a <= 0.0f)
		return;
	unsigned int p = pixels[y * W + x];
	float pr = (float)(p >> 16 & 255) + r * a, pg = (float)(p >> 8 & 255) + g * a, pb = (float)(p & 255) + b * a;
	pixels[y * W + x] = (unsigned int)clamp255(pr) << 16 | (unsigned int)clamp255(pg) << 8 | clamp255(pb);
}

static void line(float x0, float y0, float x1, float y1, float a, float r, float g, float b)
{
	int steep = fabs(y1 - y0) > fabs(x1 - x0);
	float t;
	if (steep) {
		t = x0, x0 = y0, y0 = t;
		t = x1, x1 = y1, y1 = t;
	}
	if (x0 > x1) {
		t = x0, x0 = x1, x1 = t;
		t = y0, y0 = y1, y1 = t;
	}
	float dx = x1 - x0, gradient = dx == 0.0f ? 1.0f : (y1 - y0) / dx;
	float y = y0 + gradient * ((float)ceil(x0) - x0);
	for (int x = (int)ceil(x0); x <= (int)floor(x1); x++) {
		int iy = (int)floor(y);
		float f = y - iy;
		if (steep) {
			add_pixel(iy, x, a * (1.0f - f), r, g, b);
			add_pixel(iy + 1, x, a * f, r, g, b);
		} else {
			add_pixel(x, iy, a * (1.0f - f), r, g, b);
			add_pixel(x, iy + 1, a * f, r, g, b);
		}
		y += gradient;
	}
}

enum { RINGS = 28, SIDES = 14 };

static void draw_torus(float time)
{
	static float sx[RINGS][SIDES], sy[RINGS][SIDES], sz[RINGS][SIDES];
	float ax = time * 0.7f, ay = time * 0.45f, az = time * 0.3f;
	float cax = (float)cos(ax), sax = (float)sin(ax), cay = (float)cos(ay), say = (float)sin(ay), caz = (float)cos(az), saz = (float)sin(az);
	for (int i = 0; i < RINGS; i++) {
		float th = i * 6.283185307f / RINGS;
		for (int j = 0; j < SIDES; j++) {
			float ph = j * 6.283185307f / SIDES;
			float x = (1.0f + 0.42f * (float)cos(ph)) * (float)cos(th), y = (1.0f + 0.42f * (float)cos(ph)) * (float)sin(th), z = 0.42f * (float)sin(ph);
			float y1 = y * cax - z * sax, z1 = y * sax + z * cax;
			float x2 = x * cay + z1 * say, z2 = -x * say + z1 * cay;
			float x3 = x2 * caz - y1 * saz, y3 = x2 * saz + y1 * caz;
			float zz = z2 + 3.6f;
			sx[i][j] = W / 2.0f + x3 * H * 0.9f / zz;
			sy[i][j] = H / 2.0f + y3 * H * 0.9f / zz;
			sz[i][j] = zz;
		}
	}
	for (int i = 0; i < RINGS; i++) {
		for (int j = 0; j < SIDES; j++) {
			int i2 = (i + 1) % RINGS, j2 = (j + 1) % SIDES;
			float near1 = 1.6f - (sz[i][j] + sz[i2][j]) * 0.18f, near2 = 1.6f - (sz[i][j] + sz[i][j2]) * 0.18f;
			line(sx[i][j], sy[i][j], sx[i2][j], sy[i2][j], near1, 255.0f, 210.0f, 120.0f);
			line(sx[i][j], sy[i][j], sx[i][j2], sy[i][j2], near2 * 0.7f, 140.0f, 220.0f, 255.0f);
		}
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
	case WM_TIMER: {
		float time = (GetTickCount() - start) / 1000.0f;
		draw_tunnel(time);
		draw_torus(time);
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}
	case WM_PAINT: {
		PAINTSTRUCT ps;
		RECT r;
		HDC dc = BeginPaint(hwnd, &ps);
		GetClientRect(hwnd, &r);
		SetStretchBltMode(dc, HALFTONE);
		StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, W, H, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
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
	draw_tunnel(0.0f);
	draw_torus(0.0f);
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = W;
	info.bmiHeader.biHeight = -H;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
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
