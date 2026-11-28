/*
 * GhostMonitor — Standalone Windows GUI Launcher (GhostMonitor.exe)
 * Launches Astez core (bundled vyloz.exe or PATH vyloz) hidden without a console window.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)nShow;

    char exe_dir[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameA(NULL, exe_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 1;
    char *slash = strrchr(exe_dir, '\\');
    if (slash) *slash = '\0';

    char bundled_vyloz[MAX_PATH];
    snprintf(bundled_vyloz, sizeof(bundled_vyloz), "%s\\vyloz.exe", exe_dir);
    BOOL has_bundled = (GetFileAttributesA(bundled_vyloz) != INVALID_FILE_ATTRIBUTES);

    char cmd[2048];
    if (has_bundled) {
        snprintf(cmd, sizeof(cmd), "\"%s\" run src/main.az %s", bundled_vyloz, lpCmd ? lpCmd : "");
    } else {
        snprintf(cmd, sizeof(cmd), "vyloz run src/main.az %s", lpCmd ? lpCmd : "");
    }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, exe_dir, &si, &pi)) {
        MessageBoxA(NULL, "Failed to start GhostMonitor (vyloz.exe not found).", "GhostMonitor", MB_ICONERROR | MB_OK);
        return 1;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
