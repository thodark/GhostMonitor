# GhostMonitor v1.0.0 — Real Hardware Performance & Profiling Report

All measurements below were collected empirically on live Windows hardware with **zero simulated telemetry**.

---

## 1. Test Machine Environment

- **OS**: Microsoft Windows 10 Home Single Language 10.0.19045 (Build 19045, x64)
- **CPU**: Intel(R) Core(TM) i7-8565U CPU @ 1.80 GHz (4 Physical Cores / 8 Logical Threads)
- **GPUs**: NVIDIA GeForce MX110 (2048 MiB VRAM, Driver `582.66`, `nvml.dll`) + Intel(R) UHD Graphics 620 (DXGI)
- **RAM**: 12 GB (11.88 GiB physical)
- **Storage**: 2x NTFS SSD volumes (`C:\` 244.37 GiB, `Z:\` 231.32 GiB)
- **Network**: Qualcomm Atheros QCA9377 Wi-Fi (`GetIfTable2`)
- **Toolchain**: `astez (vyloz) 0.1.1` + MinGW-w64 `gcc -O3 -s`

---

## 2. Compiled Native Binary Sizes

| Binary | Role | Compiler Flags | Size |
| :--- | :--- | :--- | ---: |
| `native/ghost_win32_sensor.exe` | Win32 Kernel + PDH + NVML + DXGI + IPHelper raw reader | `gcc -O3 -s -Wall -Wextra` | **32.3 KB** |
| `native/ghost_desktop_shell.exe` | Win32 Layered Overlay HUD + System Tray + Global Hotkeys | `gcc -O3 -s -mwindows -Wall -Wextra` | **26.6 KB** |

---

## 3. Multi-Scenario CPU, RAM & Latency Benchmarks

Measured across all three live backend/desktop processes (`vyloz` Astez Core + `ghost_win32_sensor.exe` + `ghost_desktop_shell.exe`) over continuous 4-second windows with live hardware telemetry active:

| Scenario | Polling Cadence | Astez Core CPU | Sensor Bridge CPU | Tray/Overlay CPU | **Combined CPU** | Astez RAM | Sensor RAM *(incl. `nvml.dll`)* | Shell RAM | **Combined RAM** | Sample Latency |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Normal Active** (CPU+GPU+RAM+Disk+Net) | `1000 ms` | `0.049%` | `0.000%` | `0.049%` | **`0.098%`** | `10.78 MB` | `25.82 MB` | `6.38 MB` | **`42.98 MB`** | **`2 ms`** |
| **Gaming Mode + Click-Through Overlay** | `1000 ms` *(lite 4/5 ticks)* | `0.000%` | `0.000%` | `0.000%` | **`~0.000%`** | `10.79 MB` | `25.82 MB` | `6.44 MB` | **`43.05 MB`** | **`1 ms`** |
| **Minimized / Background Idle** | `5000 ms` | `0.000%` | `0.000%` | `0.000%` | **`~0.000%`** | `10.79 MB` | `25.82 MB` | `6.44 MB` | **`43.05 MB`** | **`4 ms`** |

### Key Profiling Findings
1. **Near-Zero CPU Impact**: Combined CPU usage across all three native/Astez processes stays under **`0.1%`** in Normal Active mode and drops to **`~0.0%`** in Gaming Mode + Floating Overlay and Minimized Idle mode.
2. **Zero Memory Growth / Leak**: Working Set RAM remained flat (`42.98 MB -> 43.05 MB -> 43.05 MB`) across transitions due to fixed-capacity O(1) `RingBuffer`s (default 60 samples) and periodic `gc()` reclamation every 30 ticks inside the Astez Actor loop. *(Note: ~17 MB of the Sensor process's 25.82 MB working set is NVIDIA's `nvml.dll` + DXGI driver mapping loaded into memory once on startup.)*
3. **Gaming Mode Lite Sampling Cuts Latency in Half**: Skipping secondary Storage & Network kernel scans on 4 out of 5 ticks reduced average sample latency from `2 ms` down to **`1 ms`** while keeping CPU, GPU, and RAM live on the Win32 Overlay HUD.
4. **Fast Startup & Clean Exit**:
   - End-to-end backend boot to `/api/health == 200`: **`1.51 s`**
   - Graceful shutdown via `/api/shutdown` (System Tray -> Exit): **`Astez exited cleanly=True`**, **`Orphan sensors=0`**, **`Orphan shells=0`**.
5. **Known Scope Note on UI Window RAM**: Opening the full interactive Dashboard uses Microsoft Edge App Mode (`--app`), which adds a Chromium renderer window only while the Dashboard is open; closing the Dashboard keeps GhostMonitor running in System Tray + optional GDI Overlay at just **`~43 MB` total RAM and `~0.0%` CPU**.

---

## 4. Test Verification Summary

- `vyloz check src/main.az`: **PASS** (`108 item(s), 123 fn(s), 608 RC-elided binding(s), 17 module(s)`)
- `vyloz test`: **11/11 PASSED** (`10` pure Astez unit tests in `src/ghostmonitor_test.az` + `1` live hardware integration test in `tests/integration_test.az`)
