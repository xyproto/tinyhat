// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in Wine.
#define STRICT
#include <string.h>
#include <windows.h>

#define W 320
#define H 200
#define TREES 12
#define FLAKES 40

static struct { int x, y; } trees[TREES], flakes[FLAKES];
static int skier_x = W / 2, dir, crash;
static long meters, best;
static unsigned long seed = 1991;
static HBITMAP frame;
static HBRUSH snow, green, brown, red, blue;
static HPEN white;

static int rnd(int n)
{
	seed = seed * 1103515245UL + 12345UL;
	return (int)((seed >> 16) % (unsigned)n);
}

static void reset(void)
{
	int i;
	for (i = 0; i < TREES; i++) {
		trees[i].x = rnd(W);
		trees[i].y = H + i * (H / TREES) * 2;
	}
	for (i = 0; i < FLAKES; i++) {
		flakes[i].x = rnd(W);
		flakes[i].y = rnd(H);
	}
	skier_x = W / 2;
	dir = 0;
	crash = 0;
	meters = 0;
}

static void step(void)
{
	int i;
	if (crash) {
		if (--crash == 0)
			reset();
		return;
	}
	skier_x += dir * 3;
	if (skier_x < 8)
		skier_x = 8;
	if (skier_x > W - 8)
		skier_x = W - 8;
	meters++;
	for (i = 0; i < TREES; i++) {
		trees[i].y -= dir ? 3 : 4;
		if (trees[i].y < -20) {
			trees[i].y = H + rnd(H);
			trees[i].x = rnd(W);
		}
		if (trees[i].y > 40 && trees[i].y < 58 && trees[i].x - skier_x < 9 && skier_x - trees[i].x < 9) {
			crash = 60;
			if (meters > best)
				best = meters;
		}
	}
	for (i = 0; i < FLAKES; i++) {
		flakes[i].y += 1 + (i & 1);
		flakes[i].x += rnd(3) - 1;
		if (flakes[i].y >= H) {
			flakes[i].y = 0;
			flakes[i].x = rnd(W);
		}
	}
}

static void draw(HDC dc)
{
	RECT r;
	POINT tri[3];
	char text[64];
	int i;
	SetRect(&r, 0, 0, W, H);
	FillRect(dc, &r, snow);
	SelectObject(dc, GetStockObject(NULL_PEN));
	for (i = 0; i < TREES; i++) {
		SelectObject(dc, brown);
		Rectangle(dc, trees[i].x - 2, trees[i].y + 10, trees[i].x + 3, trees[i].y + 16);
		SelectObject(dc, green);
		tri[0].x = trees[i].x;
		tri[0].y = trees[i].y - 12;
		tri[1].x = trees[i].x - 9;
		tri[1].y = trees[i].y + 11;
		tri[2].x = trees[i].x + 9;
		tri[2].y = trees[i].y + 11;
		Polygon(dc, tri, 3);
	}
	SelectObject(dc, crash ? red : blue);
	if (crash) {
		Ellipse(dc, skier_x - 8, 44, skier_x + 8, 54);
	} else {
		Ellipse(dc, skier_x - 3, 36, skier_x + 4, 43);
		Rectangle(dc, skier_x - 3, 43, skier_x + 4, 52);
		SelectObject(dc, red);
		Rectangle(dc, skier_x - 6 + dir * 2, 52, skier_x - 4 + dir * 2, 58);
		Rectangle(dc, skier_x + 4 + dir * 2, 52, skier_x + 6 + dir * 2, 58);
	}
	SelectObject(dc, white);
	for (i = 0; i < FLAKES; i++) {
		MoveTo(dc, flakes[i].x, flakes[i].y);
		LineTo(dc, flakes[i].x + 1, flakes[i].y + 1);
	}
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(0, 0, 128));
	wsprintf(text, "%ld m   best %ld m", meters, best);
	TextOut(dc, 4, H - 18, text, lstrlen(text));
	if (crash)
		TextOut(dc, W / 2 - 40, H / 2, "Ouch!", 5);
}

LRESULT CALLBACK __export window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
	PAINTSTRUCT ps;
	RECT r;
	HDC dc, mem;
	switch (msg) {
	case WM_TIMER:
		step();
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	case WM_PAINT:
		dc = BeginPaint(hwnd, &ps);
		mem = CreateCompatibleDC(dc);
		if (!frame)
			frame = CreateCompatibleBitmap(dc, W, H);
		SelectObject(mem, frame);
		draw(mem);
		GetClientRect(hwnd, &r);
		StretchBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, W, H, SRCCOPY);
		DeleteDC(mem);
		EndPaint(hwnd, &ps);
		return 0;
	case WM_KEYDOWN:
		if (wparam == VK_LEFT)
			dir = -1;
		else if (wparam == VK_RIGHT)
			dir = 1;
		else if (wparam == VK_ESCAPE)
			DestroyWindow(hwnd);
		return 0;
	case WM_KEYUP:
		if ((wparam == VK_LEFT && dir < 0) || (wparam == VK_RIGHT && dir > 0))
			dir = 0;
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
	snow = CreateSolidBrush(RGB(240, 248, 255));
	green = CreateSolidBrush(RGB(0, 128, 0));
	brown = CreateSolidBrush(RGB(128, 64, 0));
	red = CreateSolidBrush(RGB(220, 0, 0));
	blue = CreateSolidBrush(RGB(0, 64, 200));
	white = CreatePen(PS_SOLID, 1, RGB(160, 180, 220));
	seed += GetTickCount();
	reset();
	if (!previous) {
		memset(&wc, 0, sizeof(wc));
		wc.lpfnWndProc = window_proc;
		wc.hInstance = instance;
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
		wc.lpszClassName = "TinyHatSlope";
		RegisterClass(&wc);
	}
	hwnd = CreateWindow("TinyHatSlope", "Snow Slope (16-bit)", WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT, CW_USEDEFAULT, 2 * W + 8, 2 * H + 27, NULL, NULL, instance, NULL);
	ShowWindow(hwnd, show);
	SetTimer(hwnd, 1, 33, NULL);
	while (GetMessage(&msg, NULL, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	return msg.wParam;
}
