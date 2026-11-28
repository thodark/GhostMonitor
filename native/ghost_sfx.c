/* GhostMonitor — single-file self-extractor: unpacks embedded zip to %LOCALAPPDATA%\GhostMonitor and runs GhostMonitor.exe */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hPrev; (void)nShow; (void)lpCmd;
    HRSRC res = FindResourceA(hInst, MAKEINTRESOURCEA(101), MAKEINTRESOURCEA(10));
    if (!res) { MessageBoxA(NULL, "Embedded payload missing.", "GhostMonitor", MB_ICONERROR); return 1; }
    DWORD sz = SizeofResource(hInst, res);
    void *data = LockResource(LoadResource(hInst, res));
    if (!data || sz == 0) return 1;

    char tmp[MAX_PATH] = {0}, zip[MAX_PATH] = {0}, app[MAX_PATH] = {0};
    GetTempPathA(MAX_PATH, tmp);
    snprintf(zip, sizeof(zip), "%sghostmonitor_payload.zip", tmp);
    if (GetEnvironmentVariableA("LOCALAPPDATA", app, MAX_PATH) == 0) snprintf(app, sizeof(app), "%s", tmp);

    HANDLE fh = CreateFileA(zip, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) { MessageBoxA(NULL, "Cannot write temporary package.", "GhostMonitor", MB_ICONERROR); return 1; }
    DWORD w = 0;
    WriteFile(fh, data, sz, &w, NULL);
    CloseHandle(fh);

    /* Stop any running instance so files can be replaced, extract, then launch */
    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
        "powershell -NoProfile -WindowStyle Hidden -Command \""
        "$d='%s\\GhostMonitor'; "
        "Get-Process vyloz,ghost_win32_sensor,ghost_desktop_shell -ErrorAction SilentlyContinue | Where-Object { $_.Path -like ($d + '*') } | Stop-Process -Force; "
        "Start-Sleep -Milliseconds 400; "
        "New-Item -ItemType Directory -Force -Path $d | Out-Null; "
        "Expand-Archive -Force '%s' $d; "
        "Remove-Item -Force '%s' -ErrorAction SilentlyContinue; "
        "Start-Process -FilePath ($d + '\\GhostMonitor.exe') -WorkingDirectory $d\"",
        app, zip, zip);

    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si)); memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        MessageBoxA(NULL, "Failed to extract GhostMonitor.", "GhostMonitor", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
