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
	M_HK_EDIT,
	M_HK_TOGGLE,
	M_RESCAN,
	M_REFRESH,
};

static FluxApp *g_app = NULL;
static HWND      g_main = NULL;
static HWND      g_tray_hwnd = NULL;
static LumaMon  *g_model = NULL;
static HHOOK     g_hook = NULL;
static int       g_cap = -1;

void luma_notify_changed(void) { if (g_app) flux_app_post(g_app, xtk_msg(M_REFRESH)); }

/* ---------------- 快捷键文本 ---------------- */

static const char *vk_name(int vk)
{
	static char b [8];
	switch (vk)
	{
	case VK_UP : return "↑";
	case VK_DOWN : return "↓";
	case VK_LEFT : return "←";
	case VK_RIGHT : return "→";
	case VK_SPACE : return "Space";
	case VK_TAB : return "Tab";
	case VK_RETURN : return "Enter";
	case VK_ESCAPE : return "Esc";
	case VK_HOME : return "Home";
	case VK_END : return "End";
	case VK_PRIOR : return "PgUp";
	case VK_NEXT : return "PgDn";
	case VK_INSERT : return "Insert";
	case VK_DELETE : return "Delete";
	default : break;
	}
	if (vk >= 'A' && vk <= 'Z') { b[0] = ( char ) vk; b[1] = 0; return b; }
	if (vk >= '0' && vk <= '9') { b[0] = ( char ) vk; b[1] = 0; return b; }
	if (vk >= VK_F1 && vk <= VK_F24) { snprintf(b, sizeof(b), "F%d", vk - VK_F1 + 1); return b; }
	return "?";
}

static void hk_text(LumaMon *m, int i, char *out, int n)
{
	out[0] = 0;
	if (m->hk_mods[i] & MOD_CONTROL) strncat(out, "Ctrl + ", n - strlen(out) - 1);
	if (m->hk_mods[i] & MOD_SHIFT) strncat(out, "Shift + ", n - strlen(out) - 1);
	if (m->hk_mods[i] & MOD_ALT) strncat(out, "Alt + ", n - strlen(out) - 1);
	if (m->hk_mods[i] & MOD_WIN) strncat(out, "Win + ", n - strlen(out) - 1);
	strncat(out, vk_name(m->hk_vk[i]), n - strlen(out) - 1);
}

/* ---------------- 设置持久化（含从原生版迁移） ---------------- */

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

	/* 默认值 */
	int def_vk [3] = {VK_UP, VK_DOWN, 'B'};
	for (int i = 0; i < 3; i++)
	{
		if (m->hk_vk[i] == 0) { m->hk_vk[i] = def_vk[i]; m->hk_mods[i] = MOD_CONTROL | MOD_ALT; m->hk_en[i] = 1; }
		m->hk_ok[i] = 1;
	}

	for (int i = 0; i < 3; i++)
	{
		wchar_t key [16];
		_snwprintf(key, 16, L"hk%d", i + 1);
		wchar_t buf [64] = {0};
		GetPrivateProfileStringW(L"Xent", key, L"", buf, 64, f);
		if (!buf[0]) GetPrivateProfileStringW(L"Luma", key, L"", buf, 64, f); /* 迁移原生版 */
		int en = 1, mods = MOD_CONTROL | MOD_ALT, vk = def_vk[i];
		if (swscanf(buf, L"%d,%d,%d", &en, &mods, &vk) == 3 && vk != 0)
		{
			m->hk_en[i]   = en;
			m->hk_mods[i] = mods;
			m->hk_vk[i]   = vk;
		}
	}

	int pos = GetPrivateProfileIntW(L"Xent", L"osdpos", -999, f);
	if (pos == -999) pos = GetPrivateProfileIntW(L"Luma", L"osdpos", 1, f);
	if (pos < 0 || pos > 5) pos = 1;
	m->pos = pos;

	m->light = GetPrivateProfileIntW(L"Xent", L"lite", GetPrivateProfileIntW(L"Luma", L"lite", 0, f), f);
	m->capture_i = -1;
}

static void settings_save(LumaMon *m)
{
	wchar_t dir [MAX_PATH], f [MAX_PATH];
	wchar_t base [MAX_PATH] = {0};
	GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
	_snwprintf(dir, MAX_PATH, L"%ls\\Luma", base);
	CreateDirectoryW(dir, NULL);
	settings_path(f, MAX_PATH);
	wchar_t v [64];
	_snwprintf(v, 64, L"%d", m->pos);
	WritePrivateProfileStringW(L"Xent", L"osdpos", v, f);
	_snwprintf(v, 64, L"%d", m->light);
	WritePrivateProfileStringW(L"Xent", L"lite", v, f);
	for (int i = 0; i < 3; i++)
	{
		wchar_t key [16];
		_snwprintf(key, 16, L"hk%d", i + 1);
		_snwprintf(v, 64, L"%d,%d,%d", m->hk_en[i], m->hk_mods[i], m->hk_vk[i]);
		WritePrivateProfileStringW(L"Xent", key, v, f);
	}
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

/* ---------------- 快捷键注册 / 捕获 ---------------- */

static void hk_register_all(LumaMon *m)
{
	if (!g_tray_hwnd) return;
	for (int i = 0; i < 3; i++) UnregisterHotKey(g_tray_hwnd, i + 1);
	for (int i = 0; i < 3; i++)
	{
		m->hk_ok[i] = 0;
		if (m->hk_en[i] && m->hk_vk[i])
			m->hk_ok[i] = RegisterHotKey(g_tray_hwnd, i + 1, ( UINT ) m->hk_mods[i] | MOD_NOREPEAT, ( UINT ) m->hk_vk[i]) ? 1 : 0;
	}
}

static void capture_end(void)
{
	if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = NULL; }
	g_cap = -1;
	if (g_model) g_model->capture_i = -1;
	luma_notify_changed();
}

static LRESULT CALLBACK ll_proc(int code, WPARAM w, LPARAM l)
{
	if (code == HC_ACTION && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) && g_cap >= 0 && g_model)
	{
		KBDLLHOOKSTRUCT *k = ( KBDLLHOOKSTRUCT * ) l;
		DWORD            vk = k->vkCode;
		if (vk == VK_ESCAPE) { capture_end(); return 1; }
		if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS)
			return CallNextHookEx(g_hook, code, w, l);
		int mods = 0;
		if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
		if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
		if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
		if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
		if (mods == 0) return CallNextHookEx(g_hook, code, w, l);
		int i = g_cap;
		if (i >= 0 && i < 3)
		{
			g_model->hk_mods[i] = mods;
			g_model->hk_vk[i]   = ( int ) vk;
			g_model->hk_en[i]   = 1;
		}
		capture_end();
		settings_save(g_model);
		hk_register_all(g_model);
		return 1;
	}
	return CallNextHookEx(g_hook, code, w, l);
}

static void capture_begin(int i)
{
	if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = NULL; }
	g_cap   = i;
	g_hook  = SetWindowsHookExW(WH_KEYBOARD_LL, ll_proc, GetModuleHandleW(NULL), 0);
}

/* ---------------- 托盘 + 热键线程 ---------------- */

#define WM_TRAYMSG (WM_APP + 1)
#define WM_CAPTURE (WM_APP + 2)
#define ID_TRAY 1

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
		if (g_main) { ShowWindow(g_main, SW_SHOW); SetForegroundWindow(g_main); }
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
	case WM_CAPTURE :
		capture_begin(( int ) wp);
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
	LumaMon *m = ( LumaMon * ) param;
	WNDCLASSEXW wc = {sizeof(wc)};
	wc.lpfnWndProc   = tray_proc;
	wc.hInstance     = GetModuleHandleW(NULL);
	wc.lpszClassName = L"LumaXentTray";
	RegisterClassExW(&wc);
	HWND hwnd = CreateWindowExW(0, L"LumaXentTray", L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
	if (!hwnd) return 0;
	g_tray_hwnd = hwnd;

	hk_register_all(m);

	HICON ic = ( HICON ) LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
	if (!ic) ic = LoadIconW(NULL, IDI_APPLICATION);
	NOTIFYICONDATAW nid = {0};
	nid.cbSize           = sizeof(nid);
	nid.hWnd             = hwnd;
	nid.uID              = ID_TRAY;
	nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
	nid.uCallbackMessage = WM_TRAYMSG;
	nid.hIcon            = ic;
	wcscpy(nid.szTip, L"Luma (Xent)");
	Shell_NotifyIconW(NIM_ADD, &nid);

	osd_start(m);

	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (g_hook) UnhookWindowsHookEx(g_hook);
	Shell_NotifyIconW(NIM_DELETE, &nid);
	return 0;
}

/* ---------------- DWM 深色标题栏 ---------------- */

static void apply_dark_frame(HWND hwnd)
{
	BOOL on = TRUE;
	DwmSetWindowAttribute(hwnd, 20, &on, sizeof(on));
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

	HICON big = ( HICON ) LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
	if (big) SendMessageW(g_main, WM_SETICON, ICON_BIG, ( LPARAM ) big);
	HICON sm = ( HICON ) LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
	if (sm) SendMessageW(g_main, WM_SETICON, ICON_SMALL, ( LPARAM ) sm);

	ShowWindow(g_main, SW_SHOWNORMAL);
	SetForegroundWindow(g_main);
	CreateThread(NULL, 0, tray_thread, user, 0, NULL);
}

/* ---------------- 更新 ---------------- */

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
	case M_HK_EDIT :
		if (msg.i >= 0 && msg.i < 3)
		{
			m->capture_i = msg.i;
			if (g_tray_hwnd) PostMessageW(g_tray_hwnd, WM_CAPTURE, ( WPARAM ) msg.i, 0);
		}
		break;
	case M_HK_TOGGLE :
		if (msg.i >= 0 && msg.i < 3)
		{
			m->hk_en[msg.i] = m->hk_en[msg.i] ? 0 : 1;
			settings_save(m);
			hk_register_all(m);
		}
		break;
	case M_RESCAN :
		luma_ddc_init(m);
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

static const char *kHkNames [3] = {"提高亮度", "降低亮度", "亮度调节条"};

static XtkEl *page_displays(XtkUi *ui, LumaMon *m)
{
	XtkEl *kids [2 * LUMA_MAXMON + 6];
	int    n = 0;

	kids[n++] = xtk_text(ui, "显示器", ( XtkTextDesc ) {.size = 28, .weight = FLUX_FONT_SEMI_BOLD});
	kids[n++] = xtk_text(ui, "拖动滑杆或滚轮调节每台显示器的亮度", ( XtkTextDesc ) {.size = 13});
	kids[n++] = xtk_button(ui, "重新扫描显示器", ( XtkButtonDesc ) {.click = xtk_msg(M_RESCAN)});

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
	XtkEl *hk [12];
	int    n = 0;
	static char bufs [3][64];

	for (int i = 0; i < 3; i++)
	{
		hk[n++] = xtk_text(ui, kHkNames[i], ( XtkTextDesc ) {.size = 14});
		if (m->capture_i == i)
			hk[n++] = xtk_button(ui, "按下新的快捷键…（Esc 取消）", ( XtkButtonDesc ) {.click = xtk_msg_i(M_HK_EDIT, i)});
		else
		{
			hk_text(m, i, bufs[i], 64);
			hk[n++] = xtk_button(ui, bufs[i], ( XtkButtonDesc ) {.click = xtk_msg_i(M_HK_EDIT, i)});
		}
		hk[n++] = xtk_switch(ui, ( XtkToggleDesc ) {.checked = m->hk_en[i] != 0, .change = xtk_msg_i(M_HK_TOGGLE, i)});
		if (!m->hk_en[i] || !m->hk_ok[i])
			hk[n++] = xtk_text(ui, m->hk_en[i] ? "注册失败（可能被占用）" : "已关闭", ( XtkTextDesc ) {.size = 12});
	}
	hk[n] = XTK_END;
	XtkEl *card1 = xtk_card(
	  ui, ( XtkStackDesc ) {.padding = {18, 14, 18, 14}, .gap = 10, .align = XENT_FLEX_ALIGN_STRETCH}, hk
	);

	XtkEl *ck2 [10];
	int    k = 0;
	ck2[k++] = xtk_text(ui, "开机自启", ( XtkTextDesc ) {.size = 14});
	ck2[k++] = xtk_switch(ui, ( XtkToggleDesc ) {.checked = m->autostart != 0, .change = xtk_msg(M_AUTO)});
	ck2[k++] = xtk_text(ui, "轻量模式（下次启动只驻留托盘）", ( XtkTextDesc ) {.size = 14});
	ck2[k++] = xtk_switch(ui, ( XtkToggleDesc ) {.checked = m->light != 0, .change = xtk_msg(M_LIGHT)});
	ck2[k++] = xtk_text(ui, "调节条出现位置（0-5）", ( XtkTextDesc ) {.size = 13});
	ck2[k++] = xtk_slider(
	  ui, ( XtkSliderDesc ) {.min = 0, .max = 5, .step = 1, .value = ( float ) m->pos, .change = xtk_msg(M_POS)}
	);
	ck2[k]   = XTK_END;
	XtkEl *card2 = xtk_card(
	  ui, ( XtkStackDesc ) {.padding = {18, 14, 18, 14}, .gap = 12, .align = XENT_FLEX_ALIGN_STRETCH}, ck2
	);

	XtkEl *kids [6];
	int    p  = 0;
	kids[p++] = xtk_text(ui, "设置", ( XtkTextDesc ) {.size = 28, .weight = FLUX_FONT_SEMI_BOLD});
	kids[p++] = xtk_text(ui, "点击快捷键按钮后按下新组合即可修改；修改即时保存并重新注册。", ( XtkTextDesc ) {.size = 13});
	kids[p++] = card1;
	kids[p++] = card2;
	kids[p]   = XTK_END;
	return xtk_column(
	  ui, ( XtkStackDesc ) {.padding = {28, 24, 28, 24}, .gap = 14, .align = XENT_FLEX_ALIGN_STRETCH, .fill = true}, kids
	);
}

static XtkEl *page_about(XtkUi *ui, LumaMon *m)
{
	( void ) m;
	XtkEl *ck [8];
	int    n    = 0;
	ck[n++]     = xtk_text(ui, "Luma · Xent (Fluxent)", ( XtkTextDesc ) {.size = 20, .weight = FLUX_FONT_SEMI_BOLD});
	ck[n++]     = xtk_text(ui, "版本 1.0", ( XtkTextDesc ) {.size = 13});
	ck[n++]     = xtk_text(ui, "轻量单文件显示器亮度控制：外接屏走 DDC/CI。", ( XtkTextDesc ) {.size = 14});
	ck[n++]     = xtk_text(ui, "界面由 Fluxent（Direct2D + DirectComposition）绘制。", ( XtkTextDesc ) {.size = 14});
	ck[n++]     = xtk_text(ui, "托盘 / 全局热键（可自定义）/ 迷你调节条 / 开机自启 / 单实例。", ( XtkTextDesc ) {.size = 13});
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

	HANDLE mtx = CreateMutexW(NULL, TRUE, L"Local\\LumaXent-Mutex");
	if (mtx && GetLastError() == ERROR_ALREADY_EXISTS)
	{
		HWND old = FindWindowW(L"FluxentWindowClass", L"Luma");
		if (old) { ShowWindow(old, SW_SHOW); SetForegroundWindow(old); }
		return 0;
	}

	flux_controls_all();

	static LumaMon model;
	model.pos = 1;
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
	int rc = flux_run(&cfg, &model, update, view);
	if (mtx) CloseHandle(mtx);
	return rc;
}
