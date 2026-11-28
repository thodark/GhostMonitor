# GhostMonitor Architecture v1.0.0 (Astez `.az`)

## 1. Design Philosophy

1. **Astez-First Modular Core (`src/`)**: All telemetry delta processing, sensor availability policies, O(1) RingBuffer time-series storage, Gaming Mode cadence, Overlay HUD formatting, Windows Startup registry management, local config persistence, HTTP API routing, and unit tests live in **Astez (`.az`)** across 17 modules (`system/`, `cpu/`, `gpu/`, `memory/`, `storage/`, `network/`, `fps/`, `gaming/`, `overlay/`, `tray/`, `settings/`, `server/`).
2. **Thin Native OS Boundary (`native/`)**:
   - `ghost_win32_sensor.c` (~32 KB `-O3 -s`): Stateless raw Windows kernel/driver reader (`__cpuid`, `GetLogicalProcessorInformationEx`, `NtQuerySystemInformation`, `CallNtPowerInformation`, PDH, `GlobalMemoryStatusEx`, `IOCTL_STORAGE_QUERY_PROPERTY`, `IOCTL_DISK_PERFORMANCE`, dynamic `nvml.dll`, dynamic `dxgi.dll`, `GetIfTable2`). Binds strictly to `127.0.0.1` loopback and supports `/sample?lite=1` for Gaming Mode.
   - `ghost_desktop_shell.c` (~27 KB `-O3 -s`): Pure Win32 GDI/User32 process providing the always-on-top translucent draggable/click-through Overlay HUD (`WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | optional WS_EX_TRANSPARENT`), System Tray icon (`Shell_NotifyIconW`), and Global Hotkeys (`RegisterHotKey`).
   - Both native binaries embed a **Parent-PID Watchdog** (`NtQueryInformationProcess` + `WaitForSingleObject`), guaranteeing zero orphan processes if `vyloz` exits unexpectedly.
3. **Zero Fabricated Telemetry**: Every sensor reading uses `{"status": "available", "value": v, "reason": null}` vs `{"status": "unavailable", "value": null, "reason": "..."}`.

---

## 2. Concurrency & Data-Flow Architecture

GhostMonitor uses CSP message passing via Astez `spawn` OS threads and `chan()` channels (zero shared mutable memory, zero unbounded queues):

```text
+------------------------------+     HTTP 127.0.0.1:47821      +-------------------------------+
| Dark UI Dashboard (Edge App) | <---------------------------> | Astez HTTP Server Thread      |
| Canvas 2D + visibilitychange |   /api/snapshot, /history,    | spawn(http.serve)             |
+------------------------------+   /settings, /gaming,         +---------------+---------------+
                                   /overlay, /network/select,                  | Actor RPC
+------------------------------+   /startup, /shutdown                         | {cmd, payload, reply}
| Win32 Desktop Shell (27 KB)  | <--------------------------->                 v
| Overlay HUD + Tray + Hotkeys |   GET /api/overlay (~180 B)   +-------------------------------+
+------------------------------+   POST /api/gaming, /overlay  | Astez Actor (Main Thread)     |
                                                               | - CpuMonitor, GpuProcessor    |
+------------------------------+   {cmd: "tick", reply}        | - Memory, Storage, Network    |
| Astez Ticker Thread          | ----------------------------> | - 8x O(1) RingBuffers         |
| spawn(run_ticker_loop)       | <---------------------------- | - GamingMode, OverlayCtrl     |
+------------------------------+      next_interval_ms         | - Settings (on-change save)   |
                                                               +---------------+---------------+
                                                                               | Loopback /sample (~1-2ms)
                                                                               v
                                                               +-------------------------------+
                                                               | Win32 Sensor Bridge (32 KB)   |
                                                               | Kernel + PDH + NVML + DXGI    |
                                                               | + GetIfTable2                 |
                                                               +-------------------------------+
```

---

## 3. Telemetry Formulas & Extensibility

- **CPU (`src/cpu/mod.az`)**: `total = d_kernel + d_user`, `busy = total - d_idle`, `pct = clamp((busy / total) * 100)` per logical core & overall; dynamic Turbo MHz via PDH `Processor Frequency * (% Processor Performance / 100)`.
- **GPU (`src/gpu/mod.az`)**: Primary NVIDIA NVML backend (`nvml.dll` loaded dynamically — safe if no NVIDIA GPU exists), plus DXGI adapter enumeration exposing AMD/Intel adapters cleanly with a uniform vendor-agnostic schema ready for ADLX/IGCL plugins. Invalid thermal `<= 0°C` readings (Optimus sleep) map to `Unavailable`.
- **Memory (`src/memory/mod.az`)**: `GlobalMemoryStatusEx` physical Total/Used/Available + Commit Charge + RingBuffer history.
- **Storage (`src/storage/mod.az`)**: `GetDiskFreeSpaceExA` + `StorageDeviceSeekPenaltyProperty` (`SSD`/`HDD`) + per-volume `IOCTL_DISK_PERFORMANCE` cumulative byte deltas (`delta * 1000 / dt_ms`).
- **Network (`src/network/mod.az`)**: `GetIfTable2` 64-bit `InOctets`/`OutOctets` deltas per physical adapter with interactive adapter selector.
- **FPS (`src/fps/mod.az`)**: Implements real `FpsTracker` (`current_fps`, `average_fps`, `low_1_percent_fps` from bounded frame-time window), reporting `Unavailable` until a real DXGI/ETW/PresentMon capture provider is attached.
- **Gaming Mode (`src/gaming/mod.az`)**: Switches sensor polls to `lite=true` on 4 of every 5 ticks (skipping Storage/Network kernel scans while preserving CPU/GPU/RAM), disables CSS transitions, reduces dashboard chart redraw cadence, and optionally enables the Win32 Overlay HUD — never terminating or modifying user processes.
