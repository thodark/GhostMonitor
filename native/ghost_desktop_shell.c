/*
 * GhostMonitor — Ultra-Light Native Win32 Desktop Shell (Stages 5 & 6)
 *
 * Provides native Windows OS capabilities controlled by the Astez (.az) core:
 *   1. Floating Translucent Always-on-Top Overlay (WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW)
 *      - Draggable when interactive; optional Click-Through (WS_EX_TRANSPARENT)
 *      - Pure GDI double-buffered rendering (~2MB RAM, ~0% CPU, zero FPS impact)
 *   2. Global Hotkeys (RegisterHotKey):
 *      - Ctrl+Shift+G : Toggle Gaming Mode
 *      - Ctrl+Shift+O : Toggle Floating Overlay
 *      - Ctrl+Shift+C : Toggle Overlay Click-Through
 *   3. System Tray Icon (Shell_NotifyIconW):
 *      - Context menu: Show Dashboard, Toggle Gaming Mode, Toggle Overlay,
 *        Toggle Click-Through, Open Settings, Exit GhostMonitor
 *   4. Parent-PID Watchdog: Auto-exits cleanly if Astez (vyloz) terminates.
 *
 * Build:
 *   gcc -O3 -s -mwindows -Wall -Wextra native/ghost_desktop_shell.c -o native/ghost_desktop_shell.exe -lws2_32 -lgdi32 -lshell32 -luser32
 */

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_TRAYICON       (WM_APP + 1)
#define TIMER_POLL_ID     1
#define TIMER_PARENT_ID   2

#define HK_GAMING_ID      101
#define HK_OVERLAY_ID     102
#define HK_CLICKTHRU_ID   103

#define IDM_SHOW_DASH     2001
#define IDM_TOGGLE_GAMING 2002
#define IDM_TOGGLE_OVL    2003
#define IDM_TOGGLE_CLICK  2004
#define IDM_OPEN_SETTINGS 2005
#define IDM_EXIT          2006

typedef struct _GM_PBI {
    PVOID Reserved1;
    PVOID PebBaseAddress;
    PVOID Reserved2[2];
    ULONG_PTR UniqueProcessId;
    ULONG_PTR InheritedFromUniqueProcessId;
} GM_PBI;

typedef LONG (WINAPI *PFN_NtQueryInformationProcess)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static uint16_t g_api_port = 47821;
static HWND g_hwnd = NULL;
static NOTIFYICONDATAW g_nid;
static HANDLE g_parent = NULL;
static HFONT g_font_title = NULL;
static HFONT g_font_body = NULL;

/* Live state synced from Astez core (/api/overlay) */
static bool g_ovl_visible = false;
static bool g_ovl_click_through = false;
static int  g_ovl_opacity = 215;
static bool g_gaming_active = false;
static char g_lines[6][96];
static int  g_line_count = 0;

static HANDLE open_parent_process(void) {
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll) return NULL;
    PFN_NtQueryInformationProcess fn =
        (PFN_NtQueryInformationProcess)(void *)GetProcAddress(ntdll, "NtQueryInformationProcess");
    if (!fn) return NULL;
    GM_PBI pbi;
    memset(&pbi, 0, sizeof(pbi));
    ULONG ret_len = 0;
    if (fn(GetCurrentProcess(), 0, &pbi, sizeof(pbi), &ret_len) != 0) return NULL;
    DWORD ppid = (DWORD)pbi.InheritedFromUniqueProcessId;
    if (ppid == 0) return NULL;
    return OpenProcess(SYNCHRONIZE, FALSE, ppid);
}

/* Ultra-light local HTTP client (127.0.0.1 only, short 400ms timeout) */
static bool http_local_req(const char *method, const char *path, const char *body, char *out_body, size_t out_cap) {
    if (out_body && out_cap > 0) out_body[0] = '\0';
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    DWORD timeout = 400;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(g_api_port);

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }

    char req[1024];
    size_t blen = body ? strlen(body) : 0;
    int rlen = snprintf(req, sizeof(req),
        "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
        method, path, g_api_port, blen, body ? body : "");
    if (rlen > 0) send(s, req, rlen, 0);

    char resp[4096];
    int total = 0;
    while (total < (int)sizeof(resp) - 1) {
        int n = recv(s, resp + total, (int)sizeof(resp) - 1 - total, 0);
        if (n <= 0) break;
        total += n;
    }
    resp[total] = '\0';
    closesocket(s);

    char *sep = strstr(resp, "\r\n\r\n");
    if (!sep) return false;
    if (out_body && out_cap > 0) {
        snprintf(out_body, out_cap, "%s", sep + 4);
    }
    return true;
}

static bool json_get_bool(const char *json, const char *key, bool fallback) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ') p++;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return fallback;
}

static int json_get_int(const char *json, const char *key, int fallback) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ') p++;
    return atoi(p);
}

static void json_get_string(const char *json, const char *key, char *dst, size_t cap) {
    dst[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p) return;
    p += strlen(pat);
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        dst[i++] = *p++;
    }
    dst[i] = '\0';
}

static void apply_overlay_window_style(void) {
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    ex |= (WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW);
    if (g_ovl_click_through) ex |= WS_EX_TRANSPARENT;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex);

    int alpha = g_ovl_opacity;
    if (alpha < 80) alpha = 80;
    if (alpha > 255) alpha = 255;
    SetLayeredWindowAttributes(g_hwnd, 0, (BYTE)alpha, LWA_ALPHA);

    int h = 38 + (g_line_count > 0 ? g_line_count : 1) * 20;
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 236, h, SWP_NOMOVE | SWP_NOACTIVATE);

    if (g_ovl_visible) {
        ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(g_hwnd, SW_HIDE);
    }
}

static void poll_overlay_state(void) {
    char body[2048];
    if (!http_local_req("GET", "/api/overlay", NULL, body, sizeof(body))) return;

    bool next_vis = json_get_bool(body, "visible", false);
    bool next_ct = json_get_bool(body, "click_through", false);
    int  next_op = json_get_int(body, "opacity", 215);
    bool next_gm = json_get_bool(body, "gaming_mode", false);

    g_gaming_active = next_gm;
    g_line_count = 0;

    const char *keys[4] = { "cpu_text", "gpu_text", "ram_text", "fps_text" };
    for (int i = 0; i < 4; ++i) {
        char val[96];
        json_get_string(body, keys[i], val, sizeof(val));
        if (val[0] && g_line_count < 6) {
            snprintf(g_lines[g_line_count++], 96, "%s", val);
        }
    }

    bool style_changed = (next_vis != g_ovl_visible) || (next_ct != g_ovl_click_through) || (next_op != g_ovl_opacity);
    g_ovl_visible = next_vis;
    g_ovl_click_through = next_ct;
    g_ovl_opacity = next_op;

    if (style_changed) {
        apply_overlay_window_style();
    } else if (g_ovl_visible) {
        int h = 38 + (g_line_count > 0 ? g_line_count : 1) * 20;
        RECT rc;
        GetWindowRect(g_hwnd, &rc);
        if ((rc.bottom - rc.top) != h) {
            SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 236, h, SWP_NOMOVE | SWP_NOACTIVATE);
        }
    }

    if (g_ovl_visible) {
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void open_dashboard_url(const char *hash_tab) {
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u%s", g_api_port, hash_tab ? hash_tab : "");
    char args[256];
    snprintf(args, sizeof(args), "--app=%s --window-size=1180,760 --disable-extensions", url);

    const char *edges[2] = {
        "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
        "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe"
    };
    for (int i = 0; i < 2; ++i) {
        if (GetFileAttributesA(edges[i]) != INVALID_FILE_ATTRIBUTES) {
            ShellExecuteA(NULL, "open", edges[i], args, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
}

static void show_tray_menu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_SHOW_DASH, L"Show Dashboard");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (g_gaming_active ? MF_CHECKED : 0), IDM_TOGGLE_GAMING, L"Gaming Mode  (Ctrl+Shift+G)");
    AppendMenuW(menu, MF_STRING | (g_ovl_visible ? MF_CHECKED : 0), IDM_TOGGLE_OVL, L"Floating Overlay  (Ctrl+Shift+O)");
    AppendMenuW(menu, MF_STRING | (g_ovl_click_through ? MF_CHECKED : 0), IDM_TOGGLE_CLICK, L"Overlay Click-Through  (Ctrl+Shift+C)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_OPEN_SETTINGS, L"Open Settings");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit GhostMonitor");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

static void paint_overlay(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ old_bmp = SelectObject(mem, bmp);

    /* Charcoal dark background */
    HBRUSH bg = CreateSolidBrush(RGB(11, 13, 18));
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    /* Accent hairline border (Cyan in Gaming Mode, Electric Blue normally) */
    COLORREF border_col = g_gaming_active ? RGB(34, 211, 238) : RGB(59, 130, 246);
    HPEN pen = CreatePen(PS_SOLID, 1, border_col);
    HGDIOBJ old_pen = SelectObject(mem, pen);
    HGDIOBJ old_br = SelectObject(mem, GetStockObject(NULL_BRUSH));
    Rectangle(mem, 0, 0, rc.right, rc.bottom);
    SelectObject(mem, old_br);
    SelectObject(mem, old_pen);
    DeleteObject(pen);

    SetBkMode(mem, TRANSPARENT);

    /* Header bar */
    SelectObject(mem, g_font_title);
    SetTextColor(mem, border_col);
    const char *hdr = g_gaming_active ? "GHOSTMONITOR  [GAMING]" : "GHOSTMONITOR  HUD";
    RECT hrc = { 10, 7, rc.right - 10, 25 };
    DrawTextA(mem, hdr, -1, &hrc, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    /* Divider */
    HPEN div_pen = CreatePen(PS_SOLID, 1, RGB(30, 38, 54));
    old_pen = SelectObject(mem, div_pen);
    MoveToEx(mem, 10, 28, NULL);
    LineTo(mem, rc.right - 10, 28);
    SelectObject(mem, old_pen);
    DeleteObject(div_pen);

    /* Metric lines */
    SelectObject(mem, g_font_body);
    SetTextColor(mem, RGB(232, 238, 247));
    for (int i = 0; i < g_line_count; ++i) {
        RECT lrc = { 10, 34 + i * 20, rc.right - 10, 52 + i * 20 };
        DrawTextA(mem, g_lines[i], -1, &lrc, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:
            return g_ovl_click_through ? HTTRANSPARENT : HTCAPTION;

        case WM_PAINT:
            paint_overlay(hwnd);
            return 0;

        case WM_TIMER:
            if (wp == TIMER_POLL_ID) {
                poll_overlay_state();
            } else if (wp == TIMER_PARENT_ID) {
                if (g_parent && WaitForSingleObject(g_parent, 0) == WAIT_OBJECT_0) {
                    DestroyWindow(hwnd);
                }
            }
            return 0;

        case WM_HOTKEY:
            if (wp == HK_GAMING_ID) {
                http_local_req("POST", "/api/gaming", "{\"toggle\":true}", NULL, 0);
                poll_overlay_state();
            } else if (wp == HK_OVERLAY_ID) {
                http_local_req("POST", "/api/overlay", "{\"toggle_visible\":true}", NULL, 0);
                poll_overlay_state();
            } else if (wp == HK_CLICKTHRU_ID) {
                http_local_req("POST", "/api/overlay", "{\"toggle_click_through\":true}", NULL, 0);
                poll_overlay_state();
            }
            return 0;

        case WM_TRAYICON:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                show_tray_menu(hwnd);
            } else if (lp == WM_LBUTTONDBLCLK) {
                open_dashboard_url("");
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDM_SHOW_DASH:
                    open_dashboard_url("");
                    break;
                case IDM_TOGGLE_GAMING:
                    http_local_req("POST", "/api/gaming", "{\"toggle\":true}", NULL, 0);
                    poll_overlay_state();
                    break;
                case IDM_TOGGLE_OVL:
                    http_local_req("POST", "/api/overlay", "{\"toggle_visible\":true}", NULL, 0);
                    poll_overlay_state();
                    break;
                case IDM_TOGGLE_CLICK:
                    http_local_req("POST", "/api/overlay", "{\"toggle_click_through\":true}", NULL, 0);
                    poll_overlay_state();
                    break;
                case IDM_OPEN_SETTINGS:
                    open_dashboard_url("#settings");
                    break;
                case IDM_EXIT:
                    http_local_req("POST", "/api/shutdown", "{}", NULL, 0);
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;

        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            UnregisterHotKey(hwnd, HK_GAMING_ID);
            UnregisterHotKey(hwnd, HK_OVERLAY_ID);
            UnregisterHotKey(hwnd, HK_CLICKTHRU_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hPrev;
    (void)nShow;
    if (lpCmd && lpCmd[0]) {
        int p = atoi(lpCmd);
        if (p > 0 && p <= 65535) g_api_port = (uint16_t)p;
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    g_parent = open_parent_process();

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
    wc.lpszClassName = L"GhostMonitorOverlayClass";
    RegisterClassExW(&wc);

    g_font_title = CreateFontW(14, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Consolas");
    g_font_body = CreateFontW(15, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Consolas");

    g_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        L"GhostMonitorOverlayClass",
        L"GhostMonitor Overlay",
        WS_POPUP,
        24, 24, 236, 120,
        NULL, NULL, hInst, NULL
    );
    if (!g_hwnd) {
        WSACleanup();
        return 1;
    }

    SetLayeredWindowAttributes(g_hwnd, 0, (BYTE)g_ovl_opacity, LWA_ALPHA);

    /* System Tray icon */
    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512)); /* IDI_APPLICATION */
    lstrcpynW(g_nid.szTip, L"GhostMonitor (Astez Core)", 128);
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    /* Global Hotkeys (Ctrl+Shift+G, Ctrl+Shift+O, Ctrl+Shift+C) */
    RegisterHotKey(g_hwnd, HK_GAMING_ID, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'G');
    RegisterHotKey(g_hwnd, HK_OVERLAY_ID, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'O');
    RegisterHotKey(g_hwnd, HK_CLICKTHRU_ID, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'C');

    /* Sync overlay every 1000ms; check parent alive every 1000ms */
    SetTimer(g_hwnd, TIMER_POLL_ID, 1000, NULL);
    SetTimer(g_hwnd, TIMER_PARENT_ID, 1000, NULL);
    poll_overlay_state();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_font_title) DeleteObject(g_font_title);
    if (g_font_body) DeleteObject(g_font_body);
    if (g_parent) CloseHandle(g_parent);
    WSACleanup();
    return 0;
}
