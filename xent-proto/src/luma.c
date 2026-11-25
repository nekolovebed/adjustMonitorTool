#include "ddc.h"
#include "osd.h"

#include <fluxent/fluxent.h>
#include <fluxent/flux_app.h>
#include <fluxent/flux_controls.h>
#include <fluxent/flux_theme.h>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

enum
{
	M_NAV = 1,
	M_BRIGHT,
	M_LIGHT,
	M_AUTO,
	M_POS,
	M_HK_UP,
	M_HK_DOWN,
	M_REFRESH,
};

static FluxApp *g_app = NULL;
static HWND      g_main = NULL;
static LumaMon  *g_model = NULL;

void luma_notify_changed(void) { if (g_app) flux_app_post(g_app, xtk_msg(M_REFRESH)); }

/* ---------------- 设置持久化 ---------------- */

static void settings_path(wchar_t *buf, int n)
{
	wchar_t base [MAX_PATH] = {0};
	GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
	_snwprintf(buf, n, L"%ls\\Luma\\settings.ini", base);
}

static void settings_load(LumaMon *m)
{
	wchar_t f [MAX_PATH];
	settings_path(f, MAX_PATH);
	m->pos   = GetPrivateProfileIntW(L"Xent", L"osdpos", 1, f);
	m->light = GetPrivateProfileIntW(L"Xent", L"lite", 0, f);
	if (m->pos < 0 || m->pos > 5) m->pos = 1;
}

static void settings_save(LumaMon *m)
{
	wchar_t dir [MAX_PATH], f [MAX_PATH];
	wchar_t base [MAX_PATH] = {0};
	GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
	_snwprintf(dir, MAX_PATH, L"%ls\\Luma", base);
	CreateDirectoryW(dir, NULL);
	settings_path(f, MAX_PATH);
	wchar_t v [8];
	_snwprintf(v, 8, L"%d", m->pos);
	WritePrivateProfileStringW(L"Xent", L"osdpos", v, f);
	_snwprintf(v, 8, L"%d", m->light);
	WritePrivateProfileStringW(L"Xent", L"lite", v, f);
}

static bool autostart_get(void)
{
	HKEY k;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &k) !=
	    ERROR_SUCCESS)
		return false;
	wchar_t buf [MAX_PATH] = {0};
	DWORD   sz             = sizeof(buf) - 2, type = 0;
	bool    e = RegQueryValueExW(k, L"LumaXent", NULL, &type, ( LPBYTE ) buf, &sz) == ERROR_SUCCESS;
	RegCloseKey(k);
	return e;
}

static void autostart_set(bool on)
{
	HKEY k;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL, 0,
	                    KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
		return;
	if (on)
	{
		wchar_t exe [MAX_PATH] = {0};
		GetModuleFileNameW(NULL, exe, MAX_PATH);
		wchar_t cmd [MAX_PATH + 8];
		_snwprintf(cmd, MAX_PATH + 8, L"\"%ls\"", exe);
		RegSetValueExW(k, L"LumaXent", 0, REG_SZ, ( const BYTE * ) cmd, ( DWORD ) ((wcslen(cmd) + 1) * sizeof(wchar_t)));
	}
	else
	{
		RegDeleteValueW(k, L"LumaXent");
	}
	RegCloseKey(k);
}

/* ---------------- 托盘 + 全局热键线程 ---------------- */

#define WM_TRAYMSG (WM_APP + 1)
#define ID_TRAY 1

static void post(int tag) { if (g_app) flux_app_post(g_app, xtk_msg(tag)); }

static void tray_menu(HWND hwnd)
{
	POINT pt;
	GetCursorPos(&pt);
	HMENU menu = CreatePopupMenu();
	AppendMenuW(menu, MF_STRING, 1, L"显示窗口");
	AppendMenuW(menu, MF_STRING, 2, L"亮度 +5%");
	AppendMenuW(menu, MF_STRING, 3, L"亮度 -5%");
	AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
	AppendMenuW(menu, MF_STRING, 4, L"退出");
	SetForegroundWindow(hwnd);
	int cmd = ( int ) TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, NULL);
	DestroyMenu(menu);
	switch (cmd)
	{
	case 1 :
		if (g_main)
		{
			ShowWindow(g_main, SW_SHOW);
			SetForegroundWindow(g_main);
		}
		break;
	case 2 : osd_nudge(5); break;
	case 3 : osd_nudge(-5); break;
	case 4 : if (g_main) PostMessageW(g_main, WM_CLOSE, 0, 0); break;
	default : break;
	}
}

static LRESULT CALLBACK tray_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_HOTKEY :
		if (wp == 1) osd_nudge(5);
		else if (wp == 2) osd_nudge(-5);
		else if (wp == 3) osd_show();
		return 0;
	case WM_TRAYMSG :
		if (LOWORD(lp) == WM_LBUTTONUP && g_main)
		{
			ShowWindow(g_main, SW_SHOW);
			SetForegroundWindow(g_main);
		}
		else if (LOWORD(lp) == WM_RBUTTONUP)
		{
			tray_menu(hwnd);
		}
		return 0;
	default : break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI tray_thread(LPVOID param)
{
	( void ) param;
	WNDCLASSEXW wc = {sizeof(wc)};
	wc.lpfnWndProc   = tray_proc;
	wc.hInstance     = GetModuleHandleW(NULL);
	wc.lpszClassName = L"LumaXentTray";
	RegisterClassExW(&wc);
	HWND hwnd = CreateWindowExW(0, L"LumaXentTray", L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
	if (!hwnd) return 0;

	RegisterHotKey(hwnd, 1, MOD_CONTROL | MOD_ALT, VK_UP);
	RegisterHotKey(hwnd, 2, MOD_CONTROL | MOD_ALT, VK_DOWN);
	RegisterHotKey(hwnd, 3, MOD_CONTROL | MOD_ALT, 'B');

	NOTIFYICONDATAW nid = {0};
	nid.cbSize           = sizeof(nid);
	nid.hWnd             = hwnd;
	nid.uID              = ID_TRAY;
	nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
	nid.uCallbackMessage = WM_TRAYMSG;
	nid.hIcon            = LoadIconW(NULL, IDI_APPLICATION);
	wcscpy(nid.szTip, L"Luma (Xent)");
	Shell_NotifyIconW(NIM_ADD, &nid);
	osd_start(g_model);

	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	Shell_NotifyIconW(NIM_DELETE, &nid);
	return 0;
}

/* ---------------- DWM 深色标题栏（消除强调色） ---------------- */

static void apply_dark_frame(HWND hwnd)
{
	BOOL on = TRUE;
	DwmSetWindowAttribute(hwnd, 20 /*IMMERSIVE_DARK_MODE*/, &on, sizeof(on));
	COLORREF cap = RGB(32, 32, 32);
	DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &cap, sizeof(cap));
	COLORREF txt = RGB(255, 255, 255);
	DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &txt, sizeof(txt));
	COLORREF bd = RGB(48, 48, 48);
	DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &bd, sizeof(bd));
}

static void on_start(FluxApp *app, void *user)
{
	g_app   = app;
	g_main  = flux_app_hwnd(app);
	g_model = ( LumaMon * ) user;
	apply_dark_frame(g_main);
	ShowWindow(g_main, SW_SHOWNORMAL);
	SetForegroundWindow(g_main);
	CreateThread(NULL, 0, tray_thread, NULL, 0, NULL);
}

/* ---------------- 模型更新 ---------------- */

static void update(void *model, XtkMsg msg)
{
	LumaMon *m = ( LumaMon * ) model;
	switch (msg.tag)
	{
	case M_NAV :
		if (msg.i >= 0 && msg.i < 3) m->page = msg.i;
		break;
	case M_BRIGHT :
		if (msg.i >= 0 && msg.i < m->n) luma_ddc_set(m, msg.i, msg.f);
		break;
	case M_LIGHT :
		m->light = msg.b ? 1 : 0;
		settings_save(m);
		break;
	case M_AUTO :
		m->autostart = msg.b ? 1 : 0;
		autostart_set(m->autostart != 0);
		break;
	case M_POS :
		m->pos = ( int ) (msg.f + 0.5f);
		settings_save(m);
		break;
	case M_HK_UP :
		if (m->n > 0) luma_ddc_set(m, 0, m->bright[0] + 5);
		break;
	case M_HK_DOWN :
		if (m->n > 0) luma_ddc_set(m, 0, m->bright[0] - 5);
		break;
	case M_REFRESH :
		break;
	default : break;
	}
}

/* ---------------- 视图 ---------------- */

static XtkNavItemDesc const kNav [3] = {
  {XTK_NAV_ITEM, "View", "显示器"},
  {XTK_NAV_ITEM, "Settings", "设置"},
  {XTK_NAV_ITEM, "Info", "关于"},
};

static XtkEl *page_displays(XtkUi *ui, LumaMon *m)
{
	XtkEl *kids [2 * LUMA_MAXMON + 4];
	int    n = 0;

	kids[n++] = xtk_text(ui, "显示器", ( XtkTextDesc ) {.size = 28, .weight = FLUX_FONT_SEMI_BOLD});
	kids[n++] = xtk_text(ui, "拖动滑杆或滚轮调节每台显示器的亮度", ( XtkTextDesc ) {.size = 13});

	for (int i = 0; i < m->n; i++)
	{
		XtkEl *ck [4];
		int    cn = 0;
		char   line [192];
		snprintf(line, sizeof(line), "%s      %.0f%%", m->name[i], m->bright[i]);
		ck[cn++] = xtk_text(ui, line, ( XtkTextDesc ) {.size = 15, .weight = FLUX_FONT_MEDIUM});
		ck[cn++] = xtk_slider(
		  ui, ( XtkSliderDesc ) {
				.min = 0, .max = 100, .step = 1, .value = m->bright[i], .change = xtk_msg_i(M_BRIGHT, i)
			  }
		);
		ck[cn]    = XTK_END;
		kids[n++] = xtk_card(
		  ui, ( XtkStackDesc ) {.padding = {18, 14, 18, 14}, .gap = 10, .align = XENT_FLEX_ALIGN_STRETCH}, ck
		);
	}
	kids[n] = XTK_END;

	return xtk_column(
	  ui, ( XtkStackDesc ) {.padding = {28, 24, 28, 24}, .gap = 14, .align = XENT_FLEX_ALIGN_STRETCH, .fill = true}, kids
	);
}

static XtkEl *page_settings(XtkUi *ui, LumaMon *m)
{
	XtkEl *ck [12];
	int    n = 0;
	ck[n++]  = xtk_text(ui, "快捷键", ( XtkTextDesc ) {.size = 13, .weight = FLUX_FONT_SEMI_BOLD});
	ck[n++]  = xtk_text(ui, "提高亮度   Ctrl + Alt + ↑", ( XtkTextDesc ) {.size = 14});
	ck[n++]  = xtk_text(ui, "降低亮度   Ctrl + Alt + ↓", ( XtkTextDesc ) {.size = 14});
	ck[n++]  = xtk_text(ui, "亮度调节条   Ctrl + Alt + B", ( XtkTextDesc ) {.size = 14});
	ck[n]    = XTK_END;
	XtkEl *card1 = xtk_card(
	  ui, ( XtkStackDesc ) {.padding = {18, 14, 18, 14}, .gap = 10, .align = XENT_FLEX_ALIGN_STRETCH}, ck
	);

	XtkEl *ck2 [10];
	int    k = 0;
	ck2[k++]  = xtk_text(ui, "开机自启", ( XtkTextDesc ) {.size = 14});
	ck2[k++]  = xtk_switch(ui, ( XtkToggleDesc ) {.checked = m->autostart != 0, .change = xtk_msg(M_AUTO)});
	ck2[k++]  = xtk_text(ui, "轻量模式（下次启动只驻留托盘）", ( XtkTextDesc ) {.size = 14});
	ck2[k++]  = xtk_switch(ui, ( XtkToggleDesc ) {.checked = m->light != 0, .change = xtk_msg(M_LIGHT)});
	ck2[k++]  = xtk_text(ui, "调节条出现位置（0-5）", ( XtkTextDesc ) {.size = 13});
	ck2[k++]  = xtk_slider(
	  ui, ( XtkSliderDesc ) {.min = 0, .max = 5, .step = 1, .value = ( float ) m->pos, .change = xtk_msg(M_POS)}
	);
	ck2[k]    = XTK_END;
	XtkEl *card2 = xtk_card(
	  ui, ( XtkStackDesc ) {.padding = {18, 14, 18, 14}, .gap = 12, .align = XENT_FLEX_ALIGN_STRETCH}, ck2
	);

	XtkEl *kids [6];
	int    p    = 0;
	kids[p++]   = xtk_text(ui, "设置", ( XtkTextDesc ) {.size = 28, .weight = FLUX_FONT_SEMI_BOLD});
	kids[p++]   = xtk_text(ui, "快捷键、开机自启与调节条出现位置", ( XtkTextDesc ) {.size = 13});
	kids[p++]   = card1;
	kids[p++]   = card2;
	kids[p]     = XTK_END;
	return xtk_column(
	  ui, ( XtkStackDesc ) {.padding = {28, 24, 28, 24}, .gap = 14, .align = XENT_FLEX_ALIGN_STRETCH, .fill = true}, kids
	);
}

static XtkEl *page_about(XtkUi *ui, LumaMon *m)
{
	( void ) m;
	XtkEl *ck [6];
	int    n    = 0;
	ck[n++]     = xtk_text(ui, "Luma · Xent (Fluxent) 原型", ( XtkTextDesc ) {.size = 20, .weight = FLUX_FONT_SEMI_BOLD});
	ck[n++]     = xtk_text(ui, "版本 0.2", ( XtkTextDesc ) {.size = 13});
	ck[n++]     = xtk_text(ui, "轻量单文件显示器亮度控制：外接屏走 DDC/CI。", ( XtkTextDesc ) {.size = 14});
	ck[n++]     = xtk_text(ui, "界面由 Fluxent（Direct2D + DirectComposition）绘制。", ( XtkTextDesc ) {.size = 14});
	ck[n++]     = xtk_text(ui, "托盘 + 全局热键 + 设置持久化已接。", ( XtkTextDesc ) {.size = 13});
	ck[n]       = XTK_END;
	XtkEl *card = xtk_card(
	  ui, ( XtkStackDesc ) {.padding = {20, 16, 20, 16}, .gap = 10, .align = XENT_FLEX_ALIGN_STRETCH}, ck
	);
	XtkEl *kids [4];
	int    p  = 0;
	kids[p++] = xtk_text(ui, "关于", ( XtkTextDesc ) {.size = 28, .weight = FLUX_FONT_SEMI_BOLD});
	kids[p++] = card;
	kids[p]   = XTK_END;
	return xtk_column(
	  ui, ( XtkStackDesc ) {.padding = {28, 24, 28, 24}, .gap = 14, .align = XENT_FLEX_ALIGN_STRETCH, .fill = true}, kids
	);
}

static XtkEl *view(XtkUi *ui, void *model)
{
	LumaMon *m = ( LumaMon * ) model;
	XtkEl   *content;
	if (m->page == 1) content = page_settings(ui, m);
	else if (m->page == 2) content = page_about(ui, m);
	else content = page_displays(ui, m);

	return xtk_grow(
	  xtk_nav(
		ui,
		( XtkNavDesc ) {
		  .items            = kNav,
		  .nitem            = 3,
		  .sel              = m->page,
		  .window_title_bar = true,
		  .app_title        = "Luma",
		  .select           = xtk_msg(M_NAV),
		},
		xtk_kids(content)
	  ),
	  1.0f
	);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int showCmd)
{
	( void ) hInst;
	( void ) hPrev;
	( void ) cmdLine;
	( void ) showCmd;

	flux_controls_all();

	static LumaMon model;
	luma_ddc_init(&model);
	settings_load(&model);
	model.autostart = autostart_get() ? 1 : 0;

	FluxAppCfg cfg = {
	  .title    = L"Luma",
	  .width    = 1100,
	  .height   = 740,
	  .theme    = FLUX_THEME_DARK,
	  .backdrop = FLUX_BACKDROP_MICA,
	  .on_start = on_start,
	  .user     = &model,
	};
	return flux_run(&cfg, &model, update, view);
}
