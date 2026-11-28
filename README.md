# GhostMonitor v2.0.0 (Astez `.az`)

**GhostMonitor** is an ultra-low-overhead native Windows hardware monitoring desktop application written in **Astez (`.az`)** (`vyloz 0.1.1+`) with thin Win32 kernel & GDI OS integration layers.

---

## Completed Roadmap (All 7 Stages Verified)

| Stage | Scope | Status |
| :---: | :--- | :--- |
| **1** | Modular Astez project architecture, Dark UI Dashboard, Canvas 2D charts | **Complete** |
| **2** | Real Windows CPU (total, per-core, Turbo MHz, ACPI temp), RAM & Storage (SSD/HDD, R/W B/s), O(1) RingBuffer, Settings | **Complete** |
| **3** | Real NVIDIA GPU telemetry via `nvml.dll` (load, VRAM, temp, clock, power) + extensible DXGI AMD/Intel discovery | **Complete** |
| **4** | Real Windows Network monitoring (`GetIfTable2`: Download/Upload B/s, totals, live Interface selector) + history charts | **Complete** |
| **5** | Gaming Mode (lite sampling, zero process tampering), Native Win32 Floating Translucent Click-Through Overlay & Global Hotkeys | **Complete** |
| **6** | Native Win32 System Tray (minimize-to-tray, quick menu, clean exit) & Windows Startup (`HKCU\...\Run`) | **Complete** |
| **7** | Multi-scenario profiling, 11 automated tests, portable Release packaging (`dist/GhostMonitor`) & Performance Report | **Complete** |

> **Honest Hardware Telemetry Policy:** Unsupported or asleep sensors (e.g., laptop CPU ACPI thermal zone not exposed by BIOS, MX110 board power draw, or detached FPS capture hook) are always reported as **`Unavailable`** with an explicit reason — never fabricated or shown as `0`.

---

## Measured Performance (Windows 10, i7-8565U + NVIDIA MX110)

| Mode | Combined CPU | Combined RAM | Sample Latency |
| :--- | :---: | :---: | :---: |
| **Normal Active (`1000ms`)** | **`0.098%`** | **`42.98 MB`** | **`2 ms`** |
| **Gaming Mode + Floating Overlay (`1000ms`)** | **`~0.000%`** | **`43.05 MB`** | **`1 ms`** |
| **Minimized Idle (`5000ms`)** | **`~0.000%`** | **`43.05 MB`** | **`4 ms`** |

Full breakdown in [docs/PERFORMANCE_REPORT.md](docs/PERFORMANCE_REPORT.md).

---

## Global Hotkeys & System Tray

- **`Ctrl + Shift + G`** — Toggle Gaming Mode (throttles secondary Storage/Network polls, disables UI animations, optionally opens Compact Overlay)
- **`Ctrl + Shift + O`** — Toggle Floating Always-on-Top Overlay HUD (draggable translucent Win32 window)
- **`Ctrl + Shift + C`** — Toggle Overlay Click-Through (`WS_EX_TRANSPARENT`)
- **System Tray** — Double-click to open Dashboard; right-click for Show Dashboard, Gaming Mode, Floating Overlay, Click-Through, Settings, and Exit GhostMonitor (graceful shutdown with 0 orphan processes).

---

## Prerequisites, Build & Run

- **Windows 10 / 11 (x64)**
- **Astez Toolchain**: `vyloz 0.1.1+` on `PATH`
- **MinGW-w64 `gcc`** (for building the 2 thin Win32 native binaries)

### Build Release Package & Verify Everything
```powershell
powershell -ExecutionPolicy Bypass -File scripts/build_release.ps1
```
This compiles `native/ghost_win32_sensor.exe` (32 KB) and `native/ghost_desktop_shell.exe` (27 KB) with `-O3 -s`, runs `vyloz check` and all 11 `vyloz test` specs, and creates the portable bundle in `dist/GhostMonitor/`.

### Run GhostMonitor
```powershell
# Launch full app (Dashboard window + System Tray + Overlay + Hotkeys)
vyloz run src/main.az

# Or run from the portable release bundle:
.\dist\GhostMonitor\GhostMonitor.bat

# Run headless (Tray + API server only, open http://127.0.0.1:47821 manually)
vyloz run src/main.az --no-window

# One-shot live hardware JSON diagnostics
vyloz run src/main.az --once
```

---

## Documentation & Source Structure

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Concurrency model, module layout & Win32 telemetry formulas
- [docs/PERFORMANCE_REPORT.md](docs/PERFORMANCE_REPORT.md) — Real measured CPU, RAM, latency & shutdown profiling
- [docs/ASTEZ_BUG_REPORT.md](docs/ASTEZ_BUG_REPORT.md) — Language feedback report resolved in `vyloz 0.1.1`
- `src/` — Modular Astez core (`system/`, `cpu/`, `gpu/`, `memory/`, `storage/`, `network/`, `fps/`, `gaming/`, `overlay/`, `tray/`, `settings/`, `server/`, `main.az`, `ghostmonitor_test.az`)
- `native/` — Thin Win32 raw syscall bridge (`ghost_win32_sensor.c`) & GDI Tray/Overlay/Hotkey shell (`ghost_desktop_shell.c`)
- `ui/` — Minimal Dark UI (`index.html`, `app.css`, `app.js`, zero-dependency Canvas 2D charts)
- `tests/` — Live Windows hardware integration test (`integration_test.az`)
