// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in Wine.
#define STRICT
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define W 320
#define H 200
#define SINES 1024
#define FONT_H 16
#define ZOOM 3
#define TEXT_BYTES 128
#define ROW(y) (pixels + (unsigned)(H - 1 - (y)) * W)

static struct { BITMAPINFOHEADER header; RGBQUAD colors[256]; } info;
static unsigned char __far *pixels;
static unsigned char letters[FONT_H][TEXT_BYTES], plasma[SINES];
static int sines[SINES], light[3], text_width;

static int wave(unsigned angle)
{
	return sines[angle & (SINES - 1)];
}

static int scale(int a, int b)
{
	return (int)((long)a * b >> 14);
}

static void make_tables(void)
{
	int i;
	for (i = 0; i < SINES / 2; i++) {
		long p = (long)i * (SINES / 2 - i);
		sines[i] = (int)((p << 13) / ((1310720L - 4 * p) >> 5));
		sines[i + SINES / 2] = -sines[i];
	}
	for (i = 0; i < SINES; i++)
		plasma[i] = (unsigned char)(8 + scale(7, sines[i]));
}

static void read_line(const char *path, char *line, int size)
{
	HFILE file = _lopen(path, READ);
	int n = file == HFILE_ERROR ? 0 : _lread(file, line, size - 1);
	line[max(n, 0)] = '\0';
	line[strcspn(line, "\r\n")] = '\0';
	if (file != HFILE_ERROR)
		_lclose(file);
}

static void make_letters(HWND hwnd)
{
	char host[40], kernel[40], machine[20], uptime[40], text[160];
	unsigned char bits[FONT_H * TEXT_BYTES];
	HDC screen = GetDC(hwnd), dc = CreateCompatibleDC(screen);
	HBITMAP bitmap = CreateBitmap(TEXT_BYTES * 8, FONT_H, 1, 1, NULL), old = SelectObject(dc, bitmap);
	int length;
	long minutes;
	read_line("Z:\\proc\\sys\\kernel\\hostname", host, sizeof(host));
	read_line("Z:\\proc\\sys\\kernel\\osrelease", kernel, sizeof(kernel));
	read_line("Z:\\proc\\sys\\kernel\\arch", machine, sizeof(machine));
	read_line("Z:\\proc\\uptime", uptime, sizeof(uptime));
	if (strchr(kernel, '.'))
		strchr(kernel, '.')[1 + strcspn(strchr(kernel, '.') + 1, ".-")] = '\0';
	minutes = atol(uptime) / 60;
	length = wsprintf(text, "%s @ %s (%s) - Up: %ldh, %ldm", (LPSTR)host, (LPSTR)kernel, (LPSTR)machine, minutes / 60, minutes % 60);
	PatBlt(dc, 0, 0, TEXT_BYTES * 8, FONT_H, WHITENESS);
	SelectObject(dc, GetStockObject(OEM_FIXED_FONT));
	TextOut(dc, 0, 0, text, length);
	text_width = LOWORD(GetTextExtent(dc, text, length)) * ZOOM;
	GetBitmapBits(bitmap, sizeof(bits), bits);
	memcpy(letters, bits, sizeof(letters));
	SelectObject(dc, old);
	DeleteObject(bitmap);
	DeleteDC(dc);
	ReleaseDC(hwnd, screen);
}

static void set_color(int i, int r, int g, int b)
{
	info.colors[i].rgbRed = (BYTE)min(r, 255);
	info.colors[i].rgbGreen = (BYTE)min(g, 255);
	info.colors[i].rgbBlue = (BYTE)min(b, 255);
}

static void cycle_colors(unsigned time)
{
	int i, side;
	for (i = 0; i < 48; i++) {
		int r = 40 + scale(38, wave(i * 21 + time / 5));
		int g = 24 + scale(22, wave(i * 21 + time / 7 + 340));
		int b = 80 + scale(60, wave(i * 21 + time / 9 + 680));
		set_color(i, r, g, b);
		for (side = 0; side < 3; side++)
			set_color((side + 1) * 64 + i, r + scale(60, light[side]), g + scale(190, light[side]), b + scale(170, light[side]));
	}
	for (i = 0; i < 16; i++) {
		int level = i < 8 ? i : 15 - i;
		set_color(48 + i, level * 36, 60 + level * 28, 140 + level * 16);
	}
}

static void draw_plasma(unsigned time)
{
	static unsigned char columns[W], bends[W + H];
	int x, y;
	for (x = 0; x < W; x++)
		columns[x] = plasma[(x * 4 + time / 3 + scale(120, wave(x * 3 - time / 4))) & (SINES - 1)];
	for (x = 0; x < W + H; x++)
		bends[x] = plasma[(x * 3 - time / 2) & (SINES - 1)];
	for (y = 0; y < H; y++) {
		unsigned char __far *row = ROW(y);
		unsigned char *bend = bends + y, level = plasma[(y * 5 + time / 4) & (SINES - 1)];
		for (x = 0; x < W; x++)
			row[x] = (unsigned char)(columns[x] + bend[x] + level);
	}
}

static void draw_side(const int *px, const int *py, unsigned char color)
{
	int x, y, i;
	for (y = 0; y < H; y++) {
		unsigned char __far *row = ROW(y);
		int left = W, right = 0;
		for (i = 0; i < 4; i++) {
			int j = (i + 1) & 3;
			if ((py[i] <= y) != (py[j] <= y)) {
				x = px[i] + (int)((long)(y - py[i]) * (px[j] - px[i]) / (py[j] - py[i]));
				left = min(left, x);
				right = max(right, x);
			}
		}
		for (x = max(left, 0); x < min(right, W); x++)
			row[x] |= color;
	}
}

static void draw_cube(unsigned time)
{
	int axes[3][3], px[4], py[4], i, j, k;
	int middle_x = W / 2 + scale(70, wave(time / 11)), middle_y = 84 + scale(16, wave(time / 7));
	for (i = 0; i < 3; i++) {
		int x = i == 0 ? 60 : 0, y = i == 1 ? 60 : 0, z = i == 2 ? 60 : 0, t;
		int a = time / 6, b = time / 9;
		t = scale(y, wave(a + 256)) - scale(z, wave(a)), z = scale(y, wave(a)) + scale(z, wave(a + 256)), y = t;
		t = scale(x, wave(b + 256)) + scale(z, wave(b)), z = scale(z, wave(b + 256)) - scale(x, wave(b)), x = t;
		axes[i][0] = x, axes[i][1] = y, axes[i][2] = z;
		light[i] = abs(z) * 270;
	}
	for (i = 0; i < 6; i++) {
		int *n = axes[i >> 1], *u = axes[((i >> 1) + 1) % 3], *v = axes[((i >> 1) + 2) % 3], s = i & 1 ? 1 : -1;
		for (j = 0; j < 4; j++) {
			int p[3], su = j == 1 || j == 2 ? 1 : -1, sv = j > 1 ? 1 : -1;
			for (k = 0; k < 3; k++)
				p[k] = s * n[k] + su * u[k] + sv * v[k];
			px[j] = middle_x + (int)(p[0] * 300L / (p[2] + 400));
			py[j] = middle_y + (int)(p[1] * 300L / (p[2] + 400));
		}
		if (((long)(px[1] - px[0]) * (py[2] - py[0]) - (long)(py[1] - py[0]) * (px[2] - px[0]) < 0) == (s > 0))
			draw_side(px, py, (unsigned char)(((i >> 1) + 1) * 64));
	}
}

static void draw_text(DWORD time)
{
	int x, y, offset = (int)(time / 8 % (text_width + W)) - W;
	for (x = 0; x < W; x++) {
		int column = (x + offset) / ZOOM, top = 138 + scale(14, wave(x * 3 + (unsigned)time / 2));
		if (x + offset < 0 || x + offset >= text_width)
			continue;
		for (y = 0; y < FONT_H * ZOOM; y++)
			if (!(letters[y / ZOOM][column >> 3] & 128 >> (column & 7)))
				ROW(top + y)[x] = (unsigned char)(48 + (((top + y) / 3 + (unsigned)time / 60) & 15));
	}
}

static void draw(void)
{
	DWORD time = GetTickCount();
	draw_plasma((unsigned)time);
	draw_cube((unsigned)time);
	draw_text(time);
	cycle_colors((unsigned)time);
}

LRESULT CALLBACK __export window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc;
	switch (msg) {
	case WM_TIMER:
		draw();
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_PAINT:
		dc = BeginPaint(hwnd, &ps);
		GetClientRect(hwnd, &r);
		SetStretchBltMode(dc, COLORONCOLOR);
		StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, W, H, pixels, (BITMAPINFO __far *)&info, DIB_RGB_COLORS, SRCCOPY);
		EndPaint(hwnd, &ps);
		return 0;
	case WM_KEYDOWN:
		if (wparam == VK_ESCAPE)
			DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		KillTimer(hwnd, 1);
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProc(hwnd, msg, wparam, lparam);
}

int PASCAL WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR cmdline, int show)
{
	WNDCLASS wc;
	HWND hwnd;
	MSG msg;
	(void)cmdline;
	pixels = GlobalLock(GlobalAlloc(GMEM_FIXED, (long)W * H));
	if (!pixels)
		return 1;
	info.header.biSize = sizeof(info.header);
	info.header.biWidth = W;
	info.header.biHeight = H;
	info.header.biPlanes = 1;
	info.header.biBitCount = 8;
	make_tables();
	if (!previous) {
		memset(&wc, 0, sizeof(wc));
		wc.lpfnWndProc = window_proc;
		wc.hInstance = instance;
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
		wc.lpszClassName = "TinyHatDemo";
		RegisterClass(&wc);
	}
	hwnd = CreateWindow("TinyHatDemo", "Plasma Cube (16-bit)", WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT, CW_USEDEFAULT, 2 * W + 8, 2 * H + 27, NULL, NULL, instance, NULL);
	make_letters(hwnd);
	draw();
	ShowWindow(hwnd, show);
	SetTimer(hwnd, 1, 33, NULL);
	while (GetMessage(&msg, NULL, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	return msg.wParam;
}
