#include "osd.h"

#include <windows.h>
#include <windowsx.h>
#include <propidl.h>
#include <gdiplus.h>
#include <math.h>
#include <stdio.h>
#include <wchar.h>

extern void luma_notify_changed(void);

#define OSD_W 344
#define OSD_H 72
#define OSD_ROW 36
#define OSD_RADIUS 8

static LumaMon       *s_m;
static HWND           s_hwnd;
static ULONG_PTR      s_gdi;
static int            s_pct   = 50;
static int            s_sel   = -1; /* -1=全部，否则显示器序号 */
static bool           s_list;
static int            s_hover = -1;
static bool           s_chev;
static bool           s_drag;
static int            s_lastY;

static int  clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static int row_count(void) { return s_m->n > 1 ? s_m->n + 1 : s_m->n; }
static int row_to_sel(int row) { return s_m->n > 1 ? (row == 0 ? -1 : row - 1) : (row == 0 ? 0 : -1); }
static int sel_to_row(int sel) { return s_m->n > 1 ? (sel < 0 ? 0 : sel + 1) : (sel == 0 ? 0 : -1); }

static const wchar_t *row_name(int row)
{
	int n = s_m->n;
	if (n > 1 && row == 0) return L"全部显示器";
	int idx = n > 1 ? row - 1 : row;
	if (idx < 0 || idx >= n) return L"";
	static wchar_t buf [128];
	MultiByteToWideChar(CP_UTF8, 0, s_m->name[idx], -1, buf, 128);
	return buf;
}

static int OsdHeight(void) { return s_list ? (OSD_H + 4 + row_count() * OSD_ROW + 8) : OSD_H; }

static int target_pct(void)
{
	if (s_sel >= 0 && s_sel < s_m->n) return ( int ) (s_m->bright[s_sel] + 0.5f);
	for (int i = 0; i < s_m->n; i++)
		if (s_m->h[i]) return ( int ) (s_m->bright[i] + 0.5f);
	return s_m->n ? ( int ) (s_m->bright[0] + 0.5f) : 0;
}

static void apply(int pct)
{
	pct = clamp(pct, 0, 100);
	if (s_sel >= 0 && s_sel < s_m->n)
		luma_ddc_set(s_m, s_sel, ( float ) pct);
	else
		for (int i = 0; i < s_m->n; i++)
			if (s_m->h[i]) luma_ddc_set(s_m, i, ( float ) pct);
	s_pct = pct;
	luma_notify_changed();
}

/* ---------- 颜色 ---------- */
static DWORD accent_argb(void)
{
	DWORD v = 0, sz = sizeof(v);
	if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, NULL,
	                 &v, &sz) == ERROR_SUCCESS)
	{
		DWORD r = v & 0xFF, g = (v >> 8) & 0xFF, b = (v >> 16) & 0xFF;
		if (r + g + b > 30) return 0xFF000000u | (r) | (g << 8) | (b << 16);
	}
	return 0xFF4CC2FFu;
}

/* ---------- GDI+ 基础 ---------- */
static void fill_rect(GpGraphics *g, float x, float y, float w, float h, DWORD argb)
{
	GpSolidFill *b = NULL;
	GdipCreateSolidFill(argb, &b);
	GdipFillRectangle(g, b, x, y, w, h);
	GdipDeleteBrush(( GpBrush * ) b);
}
static void fill_ellipse(GpGraphics *g, float x, float y, float w, float h, DWORD argb)
{
	GpSolidFill *b = NULL;
	GdipCreateSolidFill(argb, &b);
	GdipFillEllipse(g, b, x, y, w, h);
	GdipDeleteBrush(( GpBrush * ) b);
}
static void draw_line(GpGraphics *g, float x1, float y1, float x2, float y2, DWORD argb, float w)
{
	GpPen *p = NULL;
	GdipCreatePen1(argb, w, UnitPixel, &p);
	GdipDrawLine(g, p, x1, y1, x2, y2);
	GdipDeletePen(p);
}
static void draw_text(
  GpGraphics *g, const wchar_t *s, float x, float y, float w, float h, float size, int bold, DWORD argb, int align
)
{
	GpFontFamily *fam = NULL;
	if (GdipCreateFontFamilyFromName(L"Segoe UI Variable Display", NULL, &fam) != Ok || !fam)
		GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &fam);
	GpFont       *font = NULL;
	GdipCreateFont(fam, size, bold ? 1 : 0, UnitPixel, &font);
	GpStringFormat *fmt = NULL;
	GdipCreateStringFormat(0, 0, &fmt);
	GdipSetStringFormatAlign(fmt, align);
	GpSolidFill *b = NULL;
	GdipCreateSolidFill(argb, &b);
	RectF r = {x, y, w, h};
	GdipDrawString(g, s, -1, font, &r, fmt, ( GpBrush * ) b);
	GdipDeleteBrush(( GpBrush * ) b);
	GdipDeleteStringFormat(fmt);
	GdipDeleteFont(font);
	GdipDeleteFontFamily(fam);
}

static void set_region(HWND h, int w, int hh)
{
	HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, hh + 1, OSD_RADIUS * 2, OSD_RADIUS * 2);
	SetWindowRgn(h, rgn, TRUE);
}

/* ---------- 渲染 ---------- */
static void paint(HDC hdc)
{
	int W = OSD_W, H = OsdHeight();
	HDC     mem = CreateCompatibleDC(hdc);
	HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
	HBITMAP old = ( HBITMAP ) SelectObject(mem, bmp);

	GpGraphics *g = NULL;
	GdipCreateFromHDC(mem, &g);
	GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
	GdipSetTextRenderingHint(g, TextRenderingHintAntiAlias);

	DWORD accent = accent_argb();
	fill_rect(g, 0, 0, ( float ) W, ( float ) H, 0xFA28282Cu); /* 面板底色 */

	int   cy = OSD_H / 2;
	/* 太阳图标 */
	fill_ellipse(g, 30 - 4, cy - 4, 8, 8, 0xFFFFFFFFu);
	for (int i = 0; i < 8; i++)
	{
		float a = ( float ) i * 3.14159265f / 4.0f;
		float dx = cosf(a), dy = sinf(a);
		draw_line(g, 30 + dx * 7.f, cy + dy * 7.f, 30 + dx * 10.f, cy + dy * 10.f, 0xFFFFFFFFu, 1.2f);
	}

	/* 滑杆 */
	float x1 = 66, x2 = 232;
	float tx = x1 + (x2 - x1) * (s_pct / 100.0f);
	fill_rect(g, x1, cy - 2, x2 - x1, 4, 0x8CFFFFFFu);
	if (tx > x1) fill_rect(g, x1, cy - 2, tx - x1, 4, accent);
	fill_ellipse(g, tx - 9, cy - 9, 18, 18, 0xC0000000u);
	fill_ellipse(g, tx - 8, cy - 8, 16, 16, accent);

	/* 数值 */
	wchar_t num [16];
	swprintf(num, 16, L"%d", s_pct);
	draw_text(g, num, ( float ) x2 + 6, 0, ( float ) (W - 52 - ( int ) x2), ( float ) OSD_H, 20.f, 1, 0xFFFFFFFFu, 2);

	/* 展开按钮 */
	float bx = W - 52, by = cy - 16;
	fill_rect(g, bx, by, 40, 32, s_chev ? 0x22FFFFFFu : 0x12FFFFFFu);
	float ccx = W - 32;
	if (s_list)
	{
		draw_line(g, ccx - 5, cy + 2, ccx, cy - 3, 0xFFFFFFFFu, 1.4f);
		draw_line(g, ccx, cy - 3, ccx + 5, cy + 2, 0xFFFFFFFFu, 1.4f);
	}
	else
	{
		draw_line(g, ccx - 5, cy - 2, ccx, cy + 3, 0xFFFFFFFFu, 1.4f);
		draw_line(g, ccx, cy + 3, ccx + 5, cy - 2, 0xFFFFFFFFu, 1.4f);
	}

	/* 展开列表 */
	if (s_list)
	{
		int y = OSD_H + 4;
		for (int i = 0; i < row_count(); i++)
		{
			int  sel = row_to_sel(i);
			bool isSel = (s_sel == sel);
			if (i == s_hover) fill_rect(g, 8, ( float ) y, ( float ) (W - 16), ( float ) OSD_ROW, 0x14FFFFFFu);
			if (isSel) fill_rect(g, 8, ( float ) y, ( float ) (W - 16), ( float ) OSD_ROW, 0x26FFFFFFu);
			draw_text(g, row_name(i), 22, ( float ) y, ( float ) (W - 90), ( float ) OSD_ROW, 14.f, 0, 0xFFFFFFFFu, 0);
			if (isSel)
			{
				float ckx = W - 34, cky = y + OSD_ROW / 2.f;
				draw_line(g, ckx - 5, cky, ckx - 1, cky + 4, accent, 1.8f);
				draw_line(g, ckx - 1, cky + 4, ckx + 5, cky - 4, accent, 1.8f);
			}
			y += OSD_ROW;
		}
	}

	GdipDeleteGraphics(g);
	BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
	SelectObject(mem, old);
	DeleteObject(bmp);
	DeleteDC(mem);
}

/* ---------- 定位 ---------- */
static void place(void)
{
	POINT pt;
	GetCursorPos(&pt);
	HMONITOR hm = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {sizeof(mi)};
	GetMonitorInfoW(hm, &mi);
	int W = OSD_W, H = OsdHeight();
	int m = 24;
	int x = mi.rcWork.left + m, y = mi.rcWork.top + m;
	switch (s_m->pos)
	{
	case 0 : x = mi.rcWork.left + m; y = mi.rcWork.top + m; break;
	case 1 : x = (mi.rcWork.left + mi.rcWork.right - W) / 2; y = mi.rcWork.top + m; break;
	case 2 : x = mi.rcWork.right - W - m; y = mi.rcWork.top + m; break;
	case 3 : x = mi.rcWork.left + m; y = mi.rcWork.bottom - H - m; break;
	case 4 : x = (mi.rcWork.left + mi.rcWork.right - W) / 2; y = mi.rcWork.bottom - H - m; break;
	default : x = mi.rcWork.right - W - m; y = mi.rcWork.bottom - H - m; break;
	}
	SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, W, H, SWP_NOACTIVATE);
	set_region(s_hwnd, W, H);
	InvalidateRect(s_hwnd, NULL, FALSE);
}

/* ---------- 窗口过程 ---------- */
static LRESULT CALLBACK osd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_MOUSEACTIVATE : return MA_NOACTIVATE;
	case WM_PAINT :
	{
		PAINTSTRUCT ps;
		HDC         hdc = BeginPaint(hwnd, &ps);
		paint(hdc);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_TIMER :
		KillTimer(hwnd, 1);
		if (!s_drag) osd_hide();
		return 0;
	case WM_MOUSEMOVE :
	{
		int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
		bool chev = (x >= OSD_W - 54 && x <= OSD_W - 10 && y <= OSD_H);
		int  hi   = -1;
		if (s_list && y > OSD_H)
		{
			int idx = (y - (OSD_H + 4)) / OSD_ROW;
			if (idx >= 0 && idx < row_count()) hi = idx;
		}
		if (s_drag)
		{
			float t = ( float ) (x - 66) / ( float ) (232 - 66);
			apply(( int ) (t * 100.f + 0.5f));
			InvalidateRect(hwnd, NULL, FALSE);
		}
		else if (chev != s_chev || hi != s_hover)
		{
			s_chev = chev;
			s_hover = hi;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		SetTimer(hwnd, 1, 2600, NULL);
		TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
		TrackMouseEvent(&tme);
		return 0;
	}
	case WM_MOUSELEAVE :
		s_chev = false;
		s_hover = -1;
		InvalidateRect(hwnd, NULL, FALSE);
		SetTimer(hwnd, 1, 2600, NULL);
		return 0;
	case WM_LBUTTONDOWN :
	{
		int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
		if (y > OSD_H)
		{
			int idx = (y - (OSD_H + 4)) / OSD_ROW;
			if (idx >= 0 && idx < row_count())
			{
				s_sel = row_to_sel(idx);
				s_list = false;
				s_pct = target_pct();
				place();
				SetTimer(hwnd, 1, 1800, NULL);
			}
			return 0;
		}
		if (x >= OSD_W - 54 && x <= OSD_W - 10)
		{
			s_list = !s_list;
			place();
			SetTimer(hwnd, 1, 5200, NULL);
			return 0;
		}
		s_drag = true;
		SetCapture(hwnd);
		float t = ( float ) (x - 66) / ( float ) (232 - 66);
		apply(( int ) (t * 100.f + 0.5f));
		SetTimer(hwnd, 1, 2600, NULL);
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}
	case WM_LBUTTONUP :
		if (s_drag)
		{
			s_drag = false;
			ReleaseCapture();
			SetTimer(hwnd, 1, 1800, NULL);
		}
		return 0;
	case WM_MOUSEWHEEL :
		if (!s_drag)
		{
			int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 5 : -5;
			apply(s_pct + d);
			SetTimer(hwnd, 1, 1800, NULL);
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	default : break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void osd_start(LumaMon *m)
{
	s_m = m;
	GdiplusStartupInput gi = {1, NULL, FALSE, NULL};
	GdiplusStartup(&s_gdi, &gi, NULL);

	WNDCLASSEXW wc = {sizeof(wc)};
	wc.lpfnWndProc   = osd_proc;
	wc.hInstance     = GetModuleHandleW(NULL);
	wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
	wc.lpszClassName = L"LumaXentOsd";
	RegisterClassExW(&wc);

	s_hwnd = CreateWindowExW(
	  WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"LumaXentOsd", L"", WS_POPUP, 0, 0, OSD_W, OSD_H, NULL,
	  NULL, wc.hInstance, NULL
	);
}

void osd_show(void)
{
	if (!s_hwnd || !s_m) return;
	s_list = false;
	s_pct  = target_pct();
	place();
	ShowWindow(s_hwnd, SW_SHOWNOACTIVATE);
	InvalidateRect(s_hwnd, NULL, FALSE);
	SetTimer(s_hwnd, 1, 2600, NULL);
}

void osd_nudge(int delta)
{
	if (!s_hwnd || !s_m) return;
	if (!IsWindowVisible(s_hwnd)) s_pct = target_pct();
	apply(s_pct + delta);
	s_list = false;
	place();
	ShowWindow(s_hwnd, SW_SHOWNOACTIVATE);
	SetTimer(s_hwnd, 1, 2200, NULL);
	InvalidateRect(s_hwnd, NULL, FALSE);
}

void osd_hide(void)
{
	if (!s_hwnd) return;
	KillTimer(s_hwnd, 1);
	ShowWindow(s_hwnd, SW_HIDE);
	s_list = false;
	s_drag = false;
}
