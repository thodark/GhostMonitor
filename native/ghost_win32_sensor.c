/*
 * GhostMonitor — Ultra-Low Overhead Win32 Raw Hardware Telemetry Sensor Bridge
 *
 * Covers Stages 2, 3, and 4 raw Windows kernel / driver counters (zero business logic):
 *   - CPU:     __cpuid, GetLogicalProcessorInformationEx, NtQuerySystemInformation,
 *              CallNtPowerInformation, PDH Turbo Clock & ACPI Thermal Zone
 *   - Memory:  GlobalMemoryStatusEx
 *   - Storage: GetLogicalDriveStringsA, GetDiskFreeSpaceExA, IOCTL_STORAGE_QUERY_PROPERTY (SSD/HDD),
 *              IOCTL_DISK_PERFORMANCE (cumulative bytes read/written)
 *   - GPU:     Dynamic nvml.dll (NVIDIA utilization, VRAM, temp, clock, power) +
 *              Dynamic dxgi.dll (enumerate AMD / Intel / other adapters cleanly)
 *   - Network: GetIfTable2 (iphlpapi.dll — all adapters, status, link speed, cumulative RX/TX bytes)
 *
 * Build:
 *   gcc -O3 -s -Wall -Wextra native/ghost_win32_sensor.c -o native/ghost_win32_sensor.exe -lws2_32 -lpdh -lpowrprof -liphlpapi
 */

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winioctl.h>
#include <netioapi.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cpuid.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define MAX_CORES 256
#define JSON_BUF_SIZE (256 * 1024)

/* --- Minimal NT structs for non-admin kernel queries --- */
typedef struct _GM_SPPI {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
    ULONG Reserved;
} GM_SPPI;

typedef struct _GM_PPI {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} GM_PPI;

typedef struct _GM_PBI {
    PVOID Reserved1;
    PVOID PebBaseAddress;
    PVOID Reserved2[2];
    ULONG_PTR UniqueProcessId;
    ULONG_PTR InheritedFromUniqueProcessId;
} GM_PBI;

typedef LONG (WINAPI *PFN_NtQuerySystemInformation)(ULONG, PVOID, ULONG, PULONG);
typedef LONG (WINAPI *PFN_NtQueryInformationProcess)(HANDLE, ULONG, PVOID, ULONG, PULONG);
typedef LONG (WINAPI *PFN_CallNtPowerInformation)(int, PVOID, ULONG, PVOID, ULONG);

/* --- Minimal NVML C ABI (dynamic load of nvml.dll, zero SDK headers required) --- */
typedef int nvmlReturn_t;
typedef void *nvmlDevice_t;

typedef struct _nvmlUtilization {
    unsigned int gpu;
    unsigned int memory;
} nvmlUtilization_t;

typedef struct _nvmlMemory {
    unsigned long long total;
    unsigned long long free;
    unsigned long long used;
} nvmlMemory_t;

typedef nvmlReturn_t (*PFN_nvmlInit_v2)(void);
typedef nvmlReturn_t (*PFN_nvmlShutdown)(void);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetCount_v2)(unsigned int *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetHandleByIndex_v2)(unsigned int, nvmlDevice_t *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetName)(nvmlDevice_t, char *, unsigned int);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetUtilizationRates)(nvmlDevice_t, nvmlUtilization_t *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetMemoryInfo)(nvmlDevice_t, nvmlMemory_t *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetTemperature)(nvmlDevice_t, unsigned int, unsigned int *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetClockInfo)(nvmlDevice_t, unsigned int, unsigned int *);
typedef nvmlReturn_t (*PFN_nvmlDeviceGetPowerUsage)(nvmlDevice_t, unsigned int *);

/* --- Minimal DXGI 1.1 COM vtable for vendor-agnostic adapter enumeration (AMD/Intel/etc.) --- */
typedef struct _GM_DXGI_ADAPTER_DESC1 {
    WCHAR Description[128];
    UINT VendorId;
    UINT DeviceId;
    UINT SubSysId;
    UINT Revision;
    SIZE_T DedicatedVideoMemory;
    SIZE_T DedicatedSystemMemory;
    SIZE_T SharedSystemMemory;
    LUID AdapterLuid;
    UINT Flags;
} GM_DXGI_ADAPTER_DESC1;

typedef struct _GM_IDXGIAdapter1 GM_IDXGIAdapter1;
typedef struct _GM_IDXGIFactory1 GM_IDXGIFactory1;

typedef struct _GM_IDXGIAdapter1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(GM_IDXGIAdapter1 *, const GUID *, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(GM_IDXGIAdapter1 *);
    ULONG   (STDMETHODCALLTYPE *Release)(GM_IDXGIAdapter1 *);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(GM_IDXGIAdapter1 *, const GUID *, UINT, const void *);
    HRESULT (STDMETHODCALLTYPE *SetPrivateDataInterface)(GM_IDXGIAdapter1 *, const GUID *, const void *);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(GM_IDXGIAdapter1 *, const GUID *, UINT *, void *);
    HRESULT (STDMETHODCALLTYPE *GetParent)(GM_IDXGIAdapter1 *, const GUID *, void **);
    HRESULT (STDMETHODCALLTYPE *EnumOutputs)(GM_IDXGIAdapter1 *, UINT, void **);
    HRESULT (STDMETHODCALLTYPE *GetDesc)(GM_IDXGIAdapter1 *, void *);
    HRESULT (STDMETHODCALLTYPE *CheckInterfaceSupport)(GM_IDXGIAdapter1 *, const GUID *, LARGE_INTEGER *);
    HRESULT (STDMETHODCALLTYPE *GetDesc1)(GM_IDXGIAdapter1 *, GM_DXGI_ADAPTER_DESC1 *);
} GM_IDXGIAdapter1Vtbl;

struct _GM_IDXGIAdapter1 {
    const GM_IDXGIAdapter1Vtbl *lpVtbl;
};

typedef struct _GM_IDXGIFactory1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(GM_IDXGIFactory1 *, const GUID *, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(GM_IDXGIFactory1 *);
    ULONG   (STDMETHODCALLTYPE *Release)(GM_IDXGIFactory1 *);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(GM_IDXGIFactory1 *, const GUID *, UINT, const void *);
    HRESULT (STDMETHODCALLTYPE *SetPrivateDataInterface)(GM_IDXGIFactory1 *, const GUID *, const void *);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(GM_IDXGIFactory1 *, const GUID *, UINT *, void *);
    HRESULT (STDMETHODCALLTYPE *GetParent)(GM_IDXGIFactory1 *, const GUID *, void **);
    HRESULT (STDMETHODCALLTYPE *EnumAdapters)(GM_IDXGIFactory1 *, UINT, void **);
    HRESULT (STDMETHODCALLTYPE *MakeWindowAssociation)(GM_IDXGIFactory1 *, HWND, UINT);
    HRESULT (STDMETHODCALLTYPE *GetWindowAssociation)(GM_IDXGIFactory1 *, HWND *);
    HRESULT (STDMETHODCALLTYPE *CreateSwapChain)(GM_IDXGIFactory1 *, void *, void *, void **);
    HRESULT (STDMETHODCALLTYPE *CreateSoftwareAdapter)(GM_IDXGIFactory1 *, HMODULE, void **);
    HRESULT (STDMETHODCALLTYPE *EnumAdapters1)(GM_IDXGIFactory1 *, UINT, GM_IDXGIAdapter1 **);
    BOOL    (STDMETHODCALLTYPE *IsCurrent)(GM_IDXGIFactory1 *);
} GM_IDXGIFactory1Vtbl;

struct _GM_IDXGIFactory1 {
    const GM_IDXGIFactory1Vtbl *lpVtbl;
};

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(const GUID *, void **);
static const GUID GM_IID_IDXGIFactory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };

typedef struct _NonNvidiaGpu {
    char name[128];
    char vendor[24];
    uint64_t vram_total_bytes;
} NonNvidiaGpu;

typedef struct _SensorContext {
    PFN_NtQuerySystemInformation fn_nt_sys_info;
    PFN_CallNtPowerInformation fn_power_info;

    char cpu_brand[128];
    uint32_t physical_cores;
    uint32_t logical_threads;

    /* Persistent PDH query */
    PDH_HQUERY pdh_query;
    PDH_HCOUNTER ctr_cpu_base_freq;
    PDH_HCOUNTER ctr_cpu_perf_pct;
    PDH_HCOUNTER ctr_thermal;
    bool pdh_ready;
    bool pdh_has_freq;
    bool pdh_has_thermal;
    bool pdh_warmed;

    /* Dynamic NVML (NVIDIA GPU) */
    HMODULE nvml_dll;
    bool nvml_ready;
    PFN_nvmlShutdown nvml_shutdown;
    PFN_nvmlDeviceGetCount_v2 nvml_get_count;
    PFN_nvmlDeviceGetHandleByIndex_v2 nvml_get_handle;
    PFN_nvmlDeviceGetName nvml_get_name;
    PFN_nvmlDeviceGetUtilizationRates nvml_get_util;
    PFN_nvmlDeviceGetMemoryInfo nvml_get_mem;
    PFN_nvmlDeviceGetTemperature nvml_get_temp;
    PFN_nvmlDeviceGetClockInfo nvml_get_clock;
    PFN_nvmlDeviceGetPowerUsage nvml_get_power;

    /* Cached non-NVIDIA DXGI adapters (AMD / Intel) */
    NonNvidiaGpu other_gpus[8];
    uint32_t other_gpu_count;

    /* Pre-allocated scratch buffers (zero per-tick malloc) */
    GM_SPPI sppi[MAX_CORES];
    GM_PPI ppi[MAX_CORES];
    char json_buf[JSON_BUF_SIZE];
} SensorContext;

static void json_escape(const char *src, char *dst, size_t dst_cap) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dst_cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= dst_cap) break;
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 0x20 && c < 0x7F) {
            dst[j++] = (char)c;
        } else if (c == '\t') {
            dst[j++] = ' ';
        }
    }
    dst[j] = '\0';
}

static void wide_to_utf8_escaped(const WCHAR *wsrc, char *dst, size_t dst_cap) {
    char tmp[256];
    tmp[0] = '\0';
    if (wsrc && wsrc[0]) {
        WideCharToMultiByte(CP_UTF8, 0, wsrc, -1, tmp, (int)sizeof(tmp), NULL, NULL);
    }
    json_escape(tmp, dst, dst_cap);
}

static void read_cpu_brand(char *out, size_t cap) {
    unsigned int regs[4] = {0};
    __cpuid(0x80000000, regs[0], regs[1], regs[2], regs[3]);
    if (regs[0] < 0x80000004) {
        snprintf(out, cap, "Unknown x86_64 Processor");
        return;
    }
    char raw[49];
    memset(raw, 0, sizeof(raw));
    for (unsigned int leaf = 0; leaf < 3; ++leaf) {
        __cpuid(0x80000002 + leaf, regs[0], regs[1], regs[2], regs[3]);
        memcpy(raw + leaf * 16, regs, 16);
    }
    raw[48] = '\0';
    char *p = raw;
    while (*p == ' ' || *p == '\t') p++;
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) p[--len] = '\0';
    json_escape(p, out, cap);
}

static void read_cpu_topology(uint32_t *phys_cores, uint32_t *logical_threads) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    *logical_threads = si.dwNumberOfProcessors;
    *phys_cores = si.dwNumberOfProcessors;

    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    if (len == 0) return;

    BYTE *buf = (BYTE *)malloc(len);
    if (!buf) return;

    if (GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
        uint32_t count = 0;
        DWORD offset = 0;
        while (offset < len) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info =
                (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + offset);
            if (info->Relationship == RelationProcessorCore) count++;
            if (info->Size == 0) break;
            offset += info->Size;
        }
        if (count > 0) *phys_cores = count;
    }
    free(buf);
}

static void init_pdh(SensorContext *ctx) {
    ctx->pdh_ready = false;
    ctx->pdh_has_freq = false;
    ctx->pdh_has_thermal = false;
    ctx->pdh_warmed = false;

    if (PdhOpenQueryW(NULL, 0, &ctx->pdh_query) != ERROR_SUCCESS) return;
    ctx->pdh_ready = true;

    PDH_STATUS s1 = PdhAddEnglishCounterW(ctx->pdh_query, L"\\Processor Information(_Total)\\Processor Frequency", 0, &ctx->ctr_cpu_base_freq);
    PDH_STATUS s2 = PdhAddEnglishCounterW(ctx->pdh_query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &ctx->ctr_cpu_perf_pct);
    if (s1 == ERROR_SUCCESS && s2 == ERROR_SUCCESS) ctx->pdh_has_freq = true;

    PDH_STATUS s3 = PdhAddEnglishCounterW(ctx->pdh_query, L"\\Thermal Zone Information(*)\\Temperature", 0, &ctx->ctr_thermal);
    if (s3 == ERROR_SUCCESS) ctx->pdh_has_thermal = true;

    if (PdhCollectQueryData(ctx->pdh_query) == ERROR_SUCCESS) ctx->pdh_warmed = true;
}

static void init_nvml(SensorContext *ctx) {
    ctx->nvml_ready = false;
    ctx->nvml_dll = LoadLibraryA("nvml.dll");
    if (!ctx->nvml_dll) return;

    PFN_nvmlInit_v2 fn_init = (PFN_nvmlInit_v2)(void *)GetProcAddress(ctx->nvml_dll, "nvmlInit_v2");
    ctx->nvml_shutdown = (PFN_nvmlShutdown)(void *)GetProcAddress(ctx->nvml_dll, "nvmlShutdown");
    ctx->nvml_get_count = (PFN_nvmlDeviceGetCount_v2)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetCount_v2");
    ctx->nvml_get_handle = (PFN_nvmlDeviceGetHandleByIndex_v2)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetHandleByIndex_v2");
    ctx->nvml_get_name = (PFN_nvmlDeviceGetName)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetName");
    ctx->nvml_get_util = (PFN_nvmlDeviceGetUtilizationRates)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetUtilizationRates");
    ctx->nvml_get_mem = (PFN_nvmlDeviceGetMemoryInfo)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetMemoryInfo");
    ctx->nvml_get_temp = (PFN_nvmlDeviceGetTemperature)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetTemperature");
    ctx->nvml_get_clock = (PFN_nvmlDeviceGetClockInfo)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetClockInfo");
    ctx->nvml_get_power = (PFN_nvmlDeviceGetPowerUsage)(void *)GetProcAddress(ctx->nvml_dll, "nvmlDeviceGetPowerUsage");

    if (fn_init && ctx->nvml_get_count && ctx->nvml_get_handle && fn_init() == 0) {
        ctx->nvml_ready = true;
    } else {
        FreeLibrary(ctx->nvml_dll);
        ctx->nvml_dll = NULL;
    }
}

static void init_dxgi_other_gpus(SensorContext *ctx) {
    ctx->other_gpu_count = 0;
    HMODULE dxgi = LoadLibraryA("dxgi.dll");
    if (!dxgi) return;
    PFN_CreateDXGIFactory1 fn = (PFN_CreateDXGIFactory1)(void *)GetProcAddress(dxgi, "CreateDXGIFactory1");
    if (!fn) {
        FreeLibrary(dxgi);
        return;
    }

    GM_IDXGIFactory1 *factory = NULL;
    if (SUCCEEDED(fn(&GM_IID_IDXGIFactory1, (void **)&factory)) && factory) {
        for (UINT idx = 0; idx < 16 && ctx->other_gpu_count < 8; ++idx) {
            GM_IDXGIAdapter1 *adapter = NULL;
            if (FAILED(factory->lpVtbl->EnumAdapters1(factory, idx, &adapter)) || !adapter) break;
            GM_DXGI_ADAPTER_DESC1 desc;
            memset(&desc, 0, sizeof(desc));
            if (SUCCEEDED(adapter->lpVtbl->GetDesc1(adapter, &desc))) {
                /* Skip Microsoft Basic Render Driver (software flag 0x2) and NVIDIA if NVML already covers it */
                bool is_software = (desc.Flags & 2u) != 0;
                bool is_nvidia = (desc.VendorId == 0x10DE);
                if (!is_software && !(is_nvidia && ctx->nvml_ready)) {
                    NonNvidiaGpu *g = &ctx->other_gpus[ctx->other_gpu_count++];
                    wide_to_utf8_escaped(desc.Description, g->name, sizeof(g->name));
                    if (desc.VendorId == 0x1002 || desc.VendorId == 0x1022) snprintf(g->vendor, sizeof(g->vendor), "AMD");
                    else if (desc.VendorId == 0x8086) snprintf(g->vendor, sizeof(g->vendor), "Intel");
                    else if (desc.VendorId == 0x10DE) snprintf(g->vendor, sizeof(g->vendor), "NVIDIA");
                    else snprintf(g->vendor, sizeof(g->vendor), "Unknown");
                    g->vram_total_bytes = (uint64_t)desc.DedicatedVideoMemory;
                }
            }
            adapter->lpVtbl->Release(adapter);
        }
        factory->lpVtbl->Release(factory);
    }
    FreeLibrary(dxgi);
}

static void init_context(SensorContext *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll) {
        ctx->fn_nt_sys_info = (PFN_NtQuerySystemInformation)(void *)GetProcAddress(ntdll, "NtQuerySystemInformation");
    }
    HMODULE powr = LoadLibraryA("powrprof.dll");
    if (powr) {
        ctx->fn_power_info = (PFN_CallNtPowerInformation)(void *)GetProcAddress(powr, "CallNtPowerInformation");
    }
    read_cpu_brand(ctx->cpu_brand, sizeof(ctx->cpu_brand));
    read_cpu_topology(&ctx->physical_cores, &ctx->logical_threads);
    if (ctx->logical_threads > MAX_CORES) ctx->logical_threads = MAX_CORES;
    init_pdh(ctx);
    init_nvml(ctx);
    init_dxgi_other_gpus(ctx);
}

static void destroy_context(SensorContext *ctx) {
    if (ctx->nvml_ready && ctx->nvml_shutdown) {
        ctx->nvml_shutdown();
        ctx->nvml_ready = false;
    }
    if (ctx->nvml_dll) {
        FreeLibrary(ctx->nvml_dll);
        ctx->nvml_dll = NULL;
    }
    if (ctx->pdh_ready) {
        PdhCloseQuery(ctx->pdh_query);
        ctx->pdh_ready = false;
    }
}

static uint64_t now_epoch_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui;
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    const uint64_t EPOCH_DIFF = 116444736000000000ULL;
    if (ui.QuadPart < EPOCH_DIFF) return 0;
    return (ui.QuadPart - EPOCH_DIFF) / 10000ULL;
}

static const char *detect_drive_kind(char drive_letter) {
    char dev_path[16];
    snprintf(dev_path, sizeof(dev_path), "\\\\.\\%c:", drive_letter);
    HANDLE h = CreateFileA(dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return "Unknown";
    STORAGE_PROPERTY_QUERY query;
    memset(&query, 0, sizeof(query));
    query.PropertyId = StorageDeviceSeekPenaltyProperty;
    query.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR desc;
    memset(&desc, 0, sizeof(desc));
    DWORD br = 0;
    const char *kind = "Unknown";
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &desc, sizeof(desc), &br, NULL)) {
        kind = desc.IncursSeekPenalty ? "HDD" : "SSD";
    }
    CloseHandle(h);
    return kind;
}

static int append_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
    if (*pos >= cap) return 0;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n < 0) return 0;
    if ((size_t)n >= cap - *pos) {
        *pos = cap - 1;
        return 0;
    }
    *pos += (size_t)n;
    return n;
}

static size_t collect_sample_json(SensorContext *ctx, bool lite_mode) {
    size_t pos = 0;
    char *b = ctx->json_buf;
    size_t cap = JSON_BUF_SIZE;

    uint64_t ts = now_epoch_ms();
    uint64_t uptime_ms = GetTickCount64();

    /* 1. PDH collection for dynamic Turbo frequency & thermal zone */
    double pdh_effective_mhz = -1.0;
    double pdh_base_mhz = -1.0;
    double temp_c = -999.0;
    const char *temp_reason = "CPU temperature sensor not exposed by Windows/BIOS without kernel driver";

    if (ctx->pdh_ready) {
        if (PdhCollectQueryData(ctx->pdh_query) == ERROR_SUCCESS && ctx->pdh_warmed) {
            if (ctx->pdh_has_freq) {
                PDH_FMT_COUNTERVALUE v_freq, v_perf;
                if (PdhGetFormattedCounterValue(ctx->ctr_cpu_base_freq, PDH_FMT_DOUBLE, NULL, &v_freq) == ERROR_SUCCESS &&
                    PdhGetFormattedCounterValue(ctx->ctr_cpu_perf_pct, PDH_FMT_DOUBLE, NULL, &v_perf) == ERROR_SUCCESS &&
                    v_freq.CStatus == ERROR_SUCCESS && v_perf.CStatus == ERROR_SUCCESS) {
                    if (v_freq.doubleValue > 0.0 && v_perf.doubleValue > 0.0) {
                        pdh_base_mhz = v_freq.doubleValue;
                        pdh_effective_mhz = v_freq.doubleValue * (v_perf.doubleValue / 100.0);
                    }
                }
            }
            if (ctx->pdh_has_thermal && !lite_mode) {
                DWORD buf_size = 0, item_count = 0;
                PDH_STATUS st = PdhGetFormattedCounterArrayW(ctx->ctr_thermal, PDH_FMT_DOUBLE, &buf_size, &item_count, NULL);
                if (st == (PDH_STATUS)PDH_MORE_DATA && buf_size > 0 && item_count > 0) {
                    PDH_FMT_COUNTERVALUE_ITEM_W *items = (PDH_FMT_COUNTERVALUE_ITEM_W *)malloc(buf_size);
                    if (items) {
                        if (PdhGetFormattedCounterArrayW(ctx->ctr_thermal, PDH_FMT_DOUBLE, &buf_size, &item_count, items) == ERROR_SUCCESS) {
                            double best = -999.0;
                            for (DWORD i = 0; i < item_count; ++i) {
                                if (items[i].FmtValue.CStatus == ERROR_SUCCESS) {
                                    double raw = items[i].FmtValue.doubleValue;
                                    double c = raw > 200.0 ? (raw - 273.15) : raw;
                                    if (c > 0.0 && c < 130.0 && c > best) best = c;
                                }
                            }
                            if (best > 0.0) {
                                temp_c = best;
                                temp_reason = "";
                            }
                        }
                        free(items);
                    }
                }
            }
        }
        ctx->pdh_warmed = true;
    }

    /* 2. Per-core cumulative CPU times */
    uint32_t core_count = ctx->logical_threads;
    bool sppi_ok = false;
    if (ctx->fn_nt_sys_info && core_count > 0) {
        ULONG ret_len = 0;
        LONG st = ctx->fn_nt_sys_info(8, ctx->sppi, (ULONG)(sizeof(GM_SPPI) * core_count), &ret_len);
        if (st == 0 && ret_len >= sizeof(GM_SPPI)) {
            uint32_t returned = ret_len / (uint32_t)sizeof(GM_SPPI);
            if (returned < core_count) core_count = returned;
            sppi_ok = true;
        }
    }

    /* 3. Per-core power frequency */
    bool ppi_ok = false;
    if (ctx->fn_power_info && core_count > 0) {
        if (ctx->fn_power_info(11, NULL, 0, ctx->ppi, (ULONG)(sizeof(GM_PPI) * core_count)) == 0) {
            ppi_ok = true;
        }
    }

    /* 4. RAM */
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    bool ram_ok = GlobalMemoryStatusEx(&ms) != 0;

    append_fmt(b, cap, &pos, "{\"timestamp_ms\":%llu,\"uptime_ms\":%llu,\"lite\":%s,",
        (unsigned long long)ts, (unsigned long long)uptime_ms, lite_mode ? "true" : "false");

    /* CPU JSON */
    append_fmt(b, cap, &pos,
        "\"cpu\":{\"brand\":\"%s\",\"physical_cores\":%u,\"logical_threads\":%u,",
        ctx->cpu_brand, ctx->physical_cores, ctx->logical_threads);
    if (pdh_effective_mhz > 0.0) {
        append_fmt(b, cap, &pos, "\"effective_mhz\":%.1f,\"base_mhz\":%.1f,", pdh_effective_mhz, pdh_base_mhz);
    } else if (ppi_ok && core_count > 0) {
        append_fmt(b, cap, &pos, "\"effective_mhz\":%lu,\"base_mhz\":%lu,",
            (unsigned long)ctx->ppi[0].CurrentMhz, (unsigned long)ctx->ppi[0].MaxMhz);
    } else {
        append_fmt(b, cap, &pos, "\"effective_mhz\":null,\"base_mhz\":null,");
    }
    if (temp_c > 0.0) {
        append_fmt(b, cap, &pos, "\"temperature_c\":%.1f,\"temperature_reason\":null,", temp_c);
    } else {
        append_fmt(b, cap, &pos, "\"temperature_c\":null,\"temperature_reason\":\"%s\",", temp_reason);
    }
    append_fmt(b, cap, &pos, "\"core_mhz\":[");
    for (uint32_t i = 0; i < core_count; ++i) {
        if (i > 0) append_fmt(b, cap, &pos, ",");
        append_fmt(b, cap, &pos, "%lu", ppi_ok ? (unsigned long)ctx->ppi[i].CurrentMhz : 0UL);
    }
    append_fmt(b, cap, &pos, "],\"core_ticks\":[");
    if (sppi_ok) {
        for (uint32_t i = 0; i < core_count; ++i) {
            if (i > 0) append_fmt(b, cap, &pos, ",");
            append_fmt(b, cap, &pos, "{\"idle\":%lld,\"kernel\":%lld,\"user\":%lld}",
                (long long)ctx->sppi[i].IdleTime.QuadPart,
                (long long)ctx->sppi[i].KernelTime.QuadPart,
                (long long)ctx->sppi[i].UserTime.QuadPart);
        }
    }
    append_fmt(b, cap, &pos, "]},");

    /* Memory JSON */
    if (ram_ok) {
        append_fmt(b, cap, &pos,
            "\"memory\":{\"ok\":true,\"total_bytes\":%llu,\"avail_bytes\":%llu,\"commit_total_bytes\":%llu,\"commit_avail_bytes\":%llu,\"load_pct\":%lu},",
            (unsigned long long)ms.ullTotalPhys, (unsigned long long)ms.ullAvailPhys,
            (unsigned long long)ms.ullTotalPageFile, (unsigned long long)ms.ullAvailPageFile,
            (unsigned long)ms.dwMemoryLoad);
    } else {
        append_fmt(b, cap, &pos, "\"memory\":{\"ok\":false},");
    }

    /* GPU JSON (Stage 3: NVIDIA NVML primary + DXGI extensible list) */
    append_fmt(b, cap, &pos, "\"gpus\":[");
    bool first_gpu = true;
    if (ctx->nvml_ready) {
        unsigned int nv_count = 0;
        if (ctx->nvml_get_count(&nv_count) == 0) {
            for (unsigned int i = 0; i < nv_count; ++i) {
                nvmlDevice_t dev = NULL;
                if (ctx->nvml_get_handle(i, &dev) != 0 || !dev) continue;

                char name_raw[128] = "NVIDIA GPU";
                char name_esc[256] = {0};
                if (ctx->nvml_get_name) ctx->nvml_get_name(dev, name_raw, sizeof(name_raw));
                json_escape(name_raw, name_esc, sizeof(name_esc));

                nvmlUtilization_t util;
                bool util_ok = ctx->nvml_get_util && (ctx->nvml_get_util(dev, &util) == 0);

                nvmlMemory_t mem;
                bool mem_ok = ctx->nvml_get_mem && (ctx->nvml_get_mem(dev, &mem) == 0);

                unsigned int temp = 0;
                bool temp_ok = ctx->nvml_get_temp && (ctx->nvml_get_temp(dev, 0 /* NVML_TEMPERATURE_GPU */, &temp) == 0);

                unsigned int clk = 0;
                bool clk_ok = ctx->nvml_get_clock && (ctx->nvml_get_clock(dev, 0 /* NVML_CLOCK_GRAPHICS */, &clk) == 0);

                unsigned int pwr_mw = 0;
                bool pwr_ok = ctx->nvml_get_power && (ctx->nvml_get_power(dev, &pwr_mw) == 0);

                if (!first_gpu) append_fmt(b, cap, &pos, ",");
                first_gpu = false;
                append_fmt(b, cap, &pos,
                    "{\"index\":%u,\"name\":\"%s\",\"vendor\":\"NVIDIA\",\"provider\":\"NVML\",", i, name_esc);
                if (util_ok) append_fmt(b, cap, &pos, "\"utilization_pct\":%u,", util.gpu);
                else append_fmt(b, cap, &pos, "\"utilization_pct\":null,");

                if (mem_ok) append_fmt(b, cap, &pos, "\"vram_used_bytes\":%llu,\"vram_total_bytes\":%llu,",
                    (unsigned long long)mem.used, (unsigned long long)mem.total);
                else append_fmt(b, cap, &pos, "\"vram_used_bytes\":null,\"vram_total_bytes\":null,");

                if (temp_ok) append_fmt(b, cap, &pos, "\"temperature_c\":%u,", temp);
                else append_fmt(b, cap, &pos, "\"temperature_c\":null,");

                if (clk_ok) append_fmt(b, cap, &pos, "\"clock_mhz\":%u,", clk);
                else append_fmt(b, cap, &pos, "\"clock_mhz\":null,");

                if (pwr_ok) append_fmt(b, cap, &pos, "\"power_watts\":%.2f}", (double)pwr_mw / 1000.0);
                else append_fmt(b, cap, &pos, "\"power_watts\":null}");
            }
        }
    }
    for (uint32_t i = 0; i < ctx->other_gpu_count; ++i) {
        NonNvidiaGpu *g = &ctx->other_gpus[i];
        if (!first_gpu) append_fmt(b, cap, &pos, ",");
        first_gpu = false;
        append_fmt(b, cap, &pos,
            "{\"index\":%u,\"name\":\"%s\",\"vendor\":\"%s\",\"provider\":\"DXGI (Telemetry plugin extensible)\","
            "\"utilization_pct\":null,\"vram_used_bytes\":null,\"vram_total_bytes\":%llu,"
            "\"temperature_c\":null,\"clock_mhz\":null,\"power_watts\":null}",
            100 + i, g->name, g->vendor, (unsigned long long)g->vram_total_bytes);
    }
    append_fmt(b, cap, &pos, "],");

    /* Storage JSON (skipped in lite Gaming Mode ticks to reduce kernel I/O calls) */
    if (lite_mode) {
        append_fmt(b, cap, &pos, "\"disks\":null,");
    } else {
        append_fmt(b, cap, &pos, "\"disks\":[");
        char drives[512];
        DWORD dlen = GetLogicalDriveStringsA(sizeof(drives) - 1, drives);
        bool first_disk = true;
        if (dlen > 0 && dlen < sizeof(drives)) {
            char *p = drives;
            while (*p) {
                UINT dtype = GetDriveTypeA(p);
                if (dtype == DRIVE_FIXED || dtype == DRIVE_REMOVABLE) {
                    ULARGE_INTEGER free_avail, total_bytes, total_free;
                    if (GetDiskFreeSpaceExA(p, &free_avail, &total_bytes, &total_free) && total_bytes.QuadPart > 0) {
                        char vol_name_raw[128] = {0}, fs_name_raw[64] = {0};
                        char vol_name[256] = {0}, fs_name[128] = {0}, mount_escaped[16] = {0};
                        GetVolumeInformationA(p, vol_name_raw, sizeof(vol_name_raw), NULL, NULL, NULL, fs_name_raw, sizeof(fs_name_raw));
                        json_escape(vol_name_raw, vol_name, sizeof(vol_name));
                        json_escape(fs_name_raw, fs_name, sizeof(fs_name));
                        json_escape(p, mount_escaped, sizeof(mount_escaped));
                        char letter = p[0];
                        const char *kind = detect_drive_kind(letter);

                        bool io_ok = false;
                        int64_t bytes_read = 0, bytes_written = 0;
                        uint32_t read_count = 0, write_count = 0;
                        char dev_path[16];
                        snprintf(dev_path, sizeof(dev_path), "\\\\.\\%c:", letter);
                        HANDLE dh = CreateFileA(dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
                        if (dh != INVALID_HANDLE_VALUE) {
                            DISK_PERFORMANCE dp;
                            memset(&dp, 0, sizeof(dp));
                            DWORD br = 0;
                            if (DeviceIoControl(dh, IOCTL_DISK_PERFORMANCE, NULL, 0, &dp, sizeof(dp), &br, NULL)) {
                                io_ok = true;
                                bytes_read = dp.BytesRead.QuadPart;
                                bytes_written = dp.BytesWritten.QuadPart;
                                read_count = dp.ReadCount;
                                write_count = dp.WriteCount;
                            }
                            CloseHandle(dh);
                        }

                        if (!first_disk) append_fmt(b, cap, &pos, ",");
                        first_disk = false;
                        append_fmt(b, cap, &pos,
                            "{\"mount\":\"%s\",\"letter\":\"%c:\",\"label\":\"%s\",\"fs\":\"%s\",\"kind\":\"%s\","
                            "\"removable\":%s,\"total_bytes\":%llu,\"free_bytes\":%llu,"
                            "\"io_supported\":%s,\"bytes_read\":%lld,\"bytes_written\":%lld,\"read_count\":%u,\"write_count\":%u}",
                            mount_escaped, letter, vol_name, fs_name[0] ? fs_name : "Unknown", kind,
                            dtype == DRIVE_REMOVABLE ? "true" : "false",
                            (unsigned long long)total_bytes.QuadPart, (unsigned long long)total_free.QuadPart,
                            io_ok ? "true" : "false", (long long)bytes_read, (long long)bytes_written,
                            read_count, write_count);
                    }
                }
                p += strlen(p) + 1;
            }
        }
        append_fmt(b, cap, &pos, "],");
    }

    /* Network JSON (Stage 4: GetIfTable2 real adapters & 64-bit octet counters) */
    if (lite_mode) {
        append_fmt(b, cap, &pos, "\"network\":null}\n");
    } else {
        append_fmt(b, cap, &pos, "\"network\":[");
        PMIB_IF_TABLE2 tbl = NULL;
        bool first_net = true;
        if (GetIfTable2(&tbl) == NO_ERROR && tbl) {
            for (ULONG i = 0; i < tbl->NumEntries; ++i) {
                const MIB_IF_ROW2 *row = &tbl->Table[i];
                /* Include physical/real network adapters (Ethernet, Wi-Fi), skip software loopback & filter drivers */
                if (!row->InterfaceAndOperStatusFlags.HardwareInterface) continue;
                if (row->Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;

                char alias_esc[256] = {0};
                char desc_esc[256] = {0};
                wide_to_utf8_escaped(row->Alias, alias_esc, sizeof(alias_esc));
                wide_to_utf8_escaped(row->Description, desc_esc, sizeof(desc_esc));

                const char *state_str = (row->OperStatus == IfOperStatusUp) ? "up" : "down";
                if (!first_net) append_fmt(b, cap, &pos, ",");
                first_net = false;
                append_fmt(b, cap, &pos,
                    "{\"id\":\"%lu\",\"name\":\"%s\",\"description\":\"%s\",\"status\":\"%s\","
                    "\"link_mbps\":%llu,\"rx_bytes\":%llu,\"tx_bytes\":%llu}",
                    (unsigned long)row->InterfaceIndex,
                    alias_esc[0] ? alias_esc : desc_esc,
                    desc_esc,
                    state_str,
                    (unsigned long long)(row->ReceiveLinkSpeed / 1000000ULL),
                    (unsigned long long)row->InOctets,
                    (unsigned long long)row->OutOctets);
            }
            FreeMibTable(tbl);
        }
        append_fmt(b, cap, &pos, "]}\n");
    }

    return pos;
}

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

static void send_http(SOCKET client, int status, const char *ctype, const char *body, size_t body_len) {
    char hdr[256];
    const char *status_text = (status == 200) ? "OK" : "Not Found";
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        status, status_text, ctype, body_len);
    if (hlen > 0) send(client, hdr, hlen, 0);
    size_t sent = 0;
    while (sent < body_len) {
        int n = send(client, body + sent, (int)(body_len - sent), 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

static int run_server(SensorContext *ctx, uint16_t port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) { WSACleanup(); return 1; }

    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR || listen(srv, 8) == SOCKET_ERROR) {
        closesocket(srv);
        WSACleanup();
        return 1;
    }

    HANDLE parent = open_parent_process();
    bool running = true;
    char req_buf[1024];

    while (running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        int ready = select(0, &rfds, NULL, NULL, &tv);
        if (ready == 0) {
            if (parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) break;
            continue;
        }
        if (ready < 0) break;

        SOCKET client = accept(srv, NULL, NULL);
        if (client == INVALID_SOCKET) continue;

        int n = recv(client, req_buf, (int)sizeof(req_buf) - 1, 0);
        if (n > 0) {
            req_buf[n] = '\0';
            if (strncmp(req_buf, "GET /sample?lite=1", 18) == 0) {
                size_t len = collect_sample_json(ctx, true);
                send_http(client, 200, "application/json", ctx->json_buf, len);
            } else if (strncmp(req_buf, "GET /sample", 11) == 0) {
                size_t len = collect_sample_json(ctx, false);
                send_http(client, 200, "application/json", ctx->json_buf, len);
            } else if (strncmp(req_buf, "GET /ping", 9) == 0) {
                const char *ok = "{\"ok\":true}";
                send_http(client, 200, "application/json", ok, strlen(ok));
            } else if (strncmp(req_buf, "GET /shutdown", 13) == 0 || strncmp(req_buf, "POST /shutdown", 14) == 0) {
                const char *bye = "{\"shutdown\":true}";
                send_http(client, 200, "application/json", bye, strlen(bye));
                running = false;
            } else {
                const char *nf = "{\"error\":\"not_found\"}";
                send_http(client, 404, "application/json", nf, strlen(nf));
            }
        }
        closesocket(client);
    }

    if (parent) CloseHandle(parent);
    closesocket(srv);
    WSACleanup();
    return 0;
}

int main(int argc, char **argv) {
    SensorContext *ctx = (SensorContext *)calloc(1, sizeof(SensorContext));
    if (!ctx) return 1;
    init_context(ctx);

    int rc = 0;
    if (argc >= 3 && strcmp(argv[1], "--serve") == 0) {
        int port = atoi(argv[2]);
        rc = (port > 0 && port <= 65535) ? run_server(ctx, (uint16_t)port) : 1;
    } else {
        collect_sample_json(ctx, false);
        fputs(ctx->json_buf, stdout);
        fflush(stdout);
    }

    destroy_context(ctx);
    free(ctx);
    return rc;
}
