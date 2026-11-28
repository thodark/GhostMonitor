/*
 * GhostMonitor — Windows GUI Launcher (GhostMonitor.exe)
 * 1. If backend already running on 127.0.0.1:47821 -> just open the Dashboard window.
 * 2. Otherwise start bundled vyloz.exe hidden (--no-window), wait for the port, then open Dashboard.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#define UI_PORT 47821

static BOOL port_open(void) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return FALSE;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(UI_PORT);
    BOOL ok = connect(s, (struct sockaddr *)&a, sizeof(a)) == 0;
    closesocket(s);
    return ok;
}

static void open_dashboard(void) {
    char url[64], args[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d", UI_PORT);
    snprintf(args, sizeof(args), "--app=%s --window-size=1200,780", url);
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

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)nShow; (void)lpCmd;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    if (port_open()) {
        open_dashboard();
        WSACleanup();
        return 0;
    }

    char exe_dir[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameA(NULL, exe_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 1;
    char *slash = strrchr(exe_dir, '\\');
    if (slash) *slash = '\0';

    char vyloz[MAX_PATH], cmd[1024];
    snprintf(vyloz, sizeof(vyloz), "%s\\vyloz.exe", exe_dir);
    if (GetFileAttributesA(vyloz) != INVALID_FILE_ATTRIBUTES)
        snprintf(cmd, sizeof(cmd), "\"%s\" run src/main.az --no-window", vyloz);
    else
        snprintf(cmd, sizeof(cmd), "vyloz run src/main.az --no-window");

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, exe_dir, &si, &pi)) {
        MessageBoxA(NULL, "Failed to start GhostMonitor backend (vyloz.exe not found).", "GhostMonitor", MB_ICONERROR);
        WSACleanup();
        return 1;
    }
    CloseHandle(pi.hThread);

    BOOL ready = FALSE;
    for (int i = 0; i < 100; ++i) { /* up to ~15s */
        if (port_open()) { ready = TRUE; break; }
        if (WaitForSingleObject(pi.hProcess, 150) == WAIT_OBJECT_0) break;
    }
    CloseHandle(pi.hProcess);

    if (ready) open_dashboard();
    else MessageBoxA(NULL, "GhostMonitor backend did not start. Make sure port 47821 is free and try again.", "GhostMonitor", MB_ICONERROR);

    WSACleanup();
    return ready ? 0 : 1;
}
