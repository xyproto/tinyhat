// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in Wine.
#include <math.h>
#include <windows.h>

enum { W = 480, H = 300, TW = 2 * W, TH = 2 * H, SINES = 4096, BALLS = 6 };

static unsigned int pixels[W * H];
static float depth_table[TW * TH], angle_table[TW * TH], dist_table[TW * TH];
static float sines[SINES];
static BITMAPINFO info;
static DWORD start;

static float wave(float turns)
{
	return sines[(int)(turns * SINES) & (SINES - 1)];
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void make_tables(void)
{
	for (int i = 0; i < SINES; i++)
		sines[i] = (float)sin(i * 6.283185307 / SINES);
	for (int y = 0; y < TH; y++) {
		for (int x = 0; x < TW; x++) {
			float dx = x - TW / 2.0f, dy = y - TH / 2.0f;
			float d = sqrtf(dx * dx + dy * dy) + 1.0f;
			int i = y * TW + x;
			depth_table[i] = 48.0f / d;
			angle_table[i] = (float)(atan2(dy, dx) / 6.283185307 + 0.5);
			dist_table[i] = d;
		}
	}
}

static void tunnel_color(int i, float time, float *r, float *g, float *b)
{
	float depth = depth_table[i] + time * 2.2f;
	float u = angle_table[i] + time * 0.03f;
	float strip = 0.5f + 0.5f * wave(u * 12.0f);
	strip = strip * strip * strip * strip;
	strip = strip * strip * strip * strip;
	float ring = 0.5f + 0.5f * wave(depth * 0.25f);
	ring = ring * ring * ring * ring;
	ring = ring * ring * ring * ring;
	float pulse = 0.5f + 0.5f * wave(depth * 0.05f - time * 0.4f);
	float fog = dist_table[i] / (dist_table[i] + 50.0f);
	float glow = 1.0f / (1.0f + dist_table[i] * dist_table[i] / 1200.0f);
	*r = (18.0f + 30.0f * ring + 40.0f * strip * pulse) * fog + 120.0f * glow;
	*g = (26.0f + 120.0f * ring + 200.0f * strip * pulse) * fog + 230.0f * glow;
	*b = (44.0f + 200.0f * ring + 255.0f * strip * pulse) * fog + 255.0f * glow;
}

static void draw(float time)
{
	float bx[BALLS], by[BALLS], bs[BALLS];
	for (int k = 0; k < BALLS; k++) {
		bx[k] = W / 2.0f + W * 0.28f * wave(time * (0.07f + k * 0.013f) + k * 0.17f);
		by[k] = H / 2.0f + H * 0.30f * wave(time * (0.05f + k * 0.017f) + k * 0.31f + 0.25f);
		bs[k] = (float)((22 + k * 4) * (22 + k * 4));
	}
	int cx = W / 2 + (int)(W * 0.18f * wave(time * 0.05f)), cy = H / 2 + (int)(H * 0.18f * wave(time * 0.04f + 0.25f));
	const float lx = -0.45f, ly = -0.6f, lz = 0.66f;
	for (int y = 0; y < H; y++) {
		unsigned int *row = pixels + y * W;
		for (int x = 0; x < W; x++) {
			int i = (y + cy) * TW + x + cx;
			float r, g, b;
			tunnel_color(i, time, &r, &g, &b);
			float f = 0.0f, gx = 0.0f, gy = 0.0f;
			for (int k = 0; k < BALLS; k++) {
				float dx = x - bx[k], dy = y - by[k];
				float d2 = dx * dx + dy * dy + 1.0f;
				float v = bs[k] / d2;
				f += v;
				gx += v * dx / d2;
				gy += v * dy / d2;
			}
			float alpha = clampf((f - 0.92f) / 0.16f, 0.0f, 1.0f);
			if (alpha > 0.0f) {
				float nx = gx * 18.0f, ny = gy * 18.0f, nz = 1.0f;
				float len = sqrtf(nx * nx + ny * ny + nz * nz);
				nx /= len, ny /= len, nz /= len;
				float rx = 2.0f * nz * nx, ry = 2.0f * nz * ny, rz = 2.0f * nz * nz - 1.0f;
				float sky = 0.5f + 0.5f * ry;
				float spec = clampf(rx * lx + ry * ly + rz * lz, 0.0f, 1.0f);
				spec *= spec, spec *= spec, spec *= spec, spec *= spec, spec *= spec;
				float rim = 1.0f - nz;
				rim *= rim;
				float bands = 0.5f + 0.5f * wave(ry * 1.5f + rx * 0.5f + time * 0.15f);
				float mr = 30.0f + 90.0f * sky * bands + 255.0f * spec + 40.0f * rim;
				float mg = 40.0f + 150.0f * sky * bands + 255.0f * spec + 220.0f * rim;
				float mb = 60.0f + 210.0f * sky * bands + 255.0f * spec + 255.0f * rim;
				r += (mr - r) * alpha;
				g += (mg - g) * alpha;
				b += (mb - b) * alpha;
			}
			row[x] = (unsigned int)clampf(r, 0.0f, 255.0f) << 16 | (unsigned int)clampf(g, 0.0f, 255.0f) << 8 | (unsigned int)clampf(b, 0.0f, 255.0f);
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
	case WM_TIMER:
		draw((GetTickCount() - start) / 1000.0f);
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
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
	draw(0.0f);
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
	wc.lpszClassName = "TinyHatChromeTunnel";
	RegisterClassA(&wc);
	HWND hwnd = CreateWindowA("TinyHatChromeTunnel", "Metaballs",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 960, 600, NULL, NULL, instance, NULL);
	ShowWindow(hwnd, show);
	SetTimer(hwnd, 1, 16, NULL);
	MSG msg;
	while (GetMessageA(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}
	return (int)msg.wParam;
}
