// GhostMonitor — Dark UI Controller & Lightweight Canvas 2D Charts (Stages 1–7)
// Zero external frameworks. All hardware monitoring runs in the Astez (.az) backend.

const state = {
  activeView: "overview",
  settings: {
    poll_interval_ms: 1000,
    reduce_when_minimized: true,
    minimized_interval_ms: 5000,
    history_capacity: 60,
    theme: "obsidian-cyan",
  },
  snapshot: null,
  history: null,
  timerId: null,
  tickCounter: 0,
};

const VIEW_META = {
  overview: ["Overview", "Real-time Windows hardware telemetry powered by Astez (.az)"],
  cpu: ["CPU", "Per-core kernel tick utilization, live Turbo frequency & sensor status"],
  gpu: ["GPU", "Real-time NVIDIA NVML telemetry & extensible DXGI adapter discovery"],
  memory: ["Memory", "Physical RAM allocation, commit charge & bounded RingBuffer timeline"],
  storage: ["Storage", "Windows logical volumes, SSD/HDD detection & live Read/Write I/O"],
  network: ["Network", "Per-interface bandwidth, transfer totals & adapter selector"],
  settings: ["Settings", "Polling cadence, Gaming Mode, Floating Overlay, System Tray & Startup"],
};

const $ = (id) => document.getElementById(id);

function formatRate(bps) {
  if (bps === null || bps === undefined) return "Unavailable";
  if (bps >= 1073741824) return `${(bps / 1073741824).toFixed(2)} GB/s`;
  if (bps >= 1048576) return `${(bps / 1048576).toFixed(2)} MB/s`;
  if (bps >= 1024) return `${(bps / 1024).toFixed(1)} KB/s`;
  return `${Math.round(bps)} B/s`;
}

function formatBytes(b) {
  if (b === null || b === undefined) return "Unavailable";
  if (b >= 1099511627776) return `${(b / 1099511627776).toFixed(2)} TiB`;
  if (b >= 1073741824) return `${(b / 1073741824).toFixed(2)} GiB`;
  if (b >= 1048576) return `${(b / 1048576).toFixed(1)} MiB`;
  if (b >= 1024) return `${(b / 1024).toFixed(1)} KiB`;
  return `${Math.round(b)} B`;
}

function formatUptime(ms) {
  if (!ms || ms <= 0) return "--";
  const sec = Math.floor(ms / 1000);
  const d = Math.floor(sec / 86400);
  const h = Math.floor((sec % 86400) / 3600);
  const m = Math.floor((sec % 3600) / 60);
  return d > 0 ? `${d}d ${h}h ${m}m` : `${h}h ${m}m`;
}

function avail(r) {
  return Boolean(r && r.status === "available" && r.value !== null && r.value !== undefined);
}

function drawLineChart(canvasId, seriesList, options = {}) {
  const canvas = $(canvasId);
  if (!canvas || canvas.offsetParent === null) return;

  const dpr = window.devicePixelRatio || 1;
  const cssW = Math.max(260, canvas.clientWidth);
  const cssH = parseInt(canvas.getAttribute("height") || "200", 10);

  if (canvas.width !== Math.floor(cssW * dpr) || canvas.height !== Math.floor(cssH * dpr)) {
    canvas.width = Math.floor(cssW * dpr);
    canvas.height = Math.floor(cssH * dpr);
  }

  const ctx = canvas.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, cssW, cssH);

  const padL = 48, padR = 12, padT = 12, padB = 20;
  const plotW = cssW - padL - padR;
  const plotH = cssH - padT - padB;

  let maxY = options.fixedMax || 100;
  if (!options.fixedMax) {
    let peak = 1024;
    for (const s of seriesList) {
      for (const v of s.data) {
        if (typeof v === "number" && v > peak) peak = v;
      }
    }
    maxY = peak * 1.15;
  }

  ctx.strokeStyle = "#1d2535";
  ctx.lineWidth = 1;
  ctx.font = "11px 'Segoe UI Variable', sans-serif";
  ctx.fillStyle = "#627089";
  ctx.textAlign = "right";
  ctx.textBaseline = "middle";

  for (let i = 0; i <= 4; i++) {
    const ratio = i / 4;
    const y = padT + plotH - ratio * plotH;
    ctx.beginPath();
    ctx.moveTo(padL, Math.round(y) + 0.5);
    ctx.lineTo(padL + plotW, Math.round(y) + 0.5);
    ctx.stroke();
    const val = maxY * ratio;
    ctx.fillText(options.formatY ? options.formatY(val) : `${Math.round(val)}%`, padL - 8, y);
  }

  for (const s of seriesList) {
    const data = s.data || [];
    const cap = Math.max(2, options.capacity || data.length || 60);
    if (data.length < 2) continue;
    const offset = cap - data.length;
    ctx.beginPath();
    let started = false, firstX = padL, lastX = padL;
    for (let i = 0; i < data.length; i++) {
      const v = data[i];
      if (typeof v !== "number") { started = false; continue; }
      const x = padL + ((offset + i) / (cap - 1)) * plotW;
      const y = padT + plotH - (Math.max(0, Math.min(maxY, v)) / maxY) * plotH;
      if (!started) { ctx.moveTo(x, y); firstX = x; started = true; }
      else ctx.lineTo(x, y);
      lastX = x;
    }
    ctx.strokeStyle = s.color;
    ctx.lineWidth = 2;
    ctx.lineJoin = "round";
    ctx.stroke();
    if (started && s.fill) {
      ctx.lineTo(lastX, padT + plotH);
      ctx.lineTo(firstX, padT + plotH);
      ctx.closePath();
      const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
      grad.addColorStop(0, s.fill);
      grad.addColorStop(1, "rgba(11, 13, 18, 0)");
      ctx.fillStyle = grad;
      ctx.fill();
    }
  }
}

function renderOverview(snap, hist, drawCharts) {
  const { cpu, gpu, memory: mem, storage: sto, network: net, fps } = snap;

  if (cpu) {
    $("ov-cpu-pct").textContent = avail(cpu.usage_pct) ? `${cpu.usage_pct.value.toFixed(1)}%` : "Warming up";
    $("ov-cpu-clock").textContent = avail(cpu.frequency_mhz) ? `${Math.round(cpu.frequency_mhz.value)} MHz` : "N/A";
    $("ov-cpu-sub").textContent = `${cpu.physical_cores}C / ${cpu.logical_threads}T • ${cpu.brand}`;
    $("spec-cpu-brand").textContent = cpu.brand;
  }

  if (gpu && gpu.primary) {
    const g = gpu.primary;
    $("ov-gpu-pct").textContent = avail(g.utilization_pct) ? `${g.utilization_pct.value.toFixed(1)}%` : "Unavailable";
    $("ov-gpu-temp").textContent = avail(g.temperature_c) ? `${Math.round(g.temperature_c.value)} °C` : "Temp N/A";
    const vramStr = avail(g.vram_used_mib) && avail(g.vram_total_mib)
      ? `${Math.round(g.vram_used_mib.value)} / ${Math.round(g.vram_total_mib.value)} MiB VRAM`
      : g.provider;
    $("ov-gpu-sub").textContent = `${g.name} • ${vramStr}`;
    $("spec-gpu-name").textContent = `${g.name} (${g.provider})`;
  } else {
    $("ov-gpu-pct").textContent = "Unavailable";
    $("ov-gpu-temp").textContent = "N/A";
    $("ov-gpu-sub").textContent = "No supported GPU";
    $("spec-gpu-name").textContent = "Unavailable";
  }

  const cpuTempStr = cpu && avail(cpu.temperature_c) ? `${cpu.temperature_c.value.toFixed(1)}°C` : "N/A";
  const gpuTempStr = gpu && avail(gpu.temperature_c) ? `${gpu.temperature_c.value.toFixed(1)}°C` : "N/A";
  $("spec-temps").textContent = `CPU: ${cpuTempStr}  •  GPU: ${gpuTempStr}`;

  if (mem && mem.available) {
    $("ov-ram-pct").textContent = avail(mem.usage_pct) ? `${mem.usage_pct.value.toFixed(1)}%` : "Unavailable";
    $("ov-ram-avail").textContent = `${mem.available_gib.toFixed(2)} GiB free`;
    $("ov-ram-sub").textContent = `${mem.used_gib.toFixed(2)} / ${mem.total_gib.toFixed(2)} GiB physical`;
    $("spec-ram-total").textContent = `${mem.used_gib.toFixed(2)} / ${mem.total_gib.toFixed(2)} GiB`;
  }

  if (net && net.available) {
    $("ov-net-iface").textContent = net.selected_name || "Adapter";
    const dn = avail(net.download_bps) ? formatRate(net.download_bps.value) : "N/A";
    const up = avail(net.upload_bps) ? formatRate(net.upload_bps.value) : "N/A";
    $("ov-net-io").textContent = `↓ ${dn} • ↑ ${up}`;
    const td = avail(net.total_downloaded_bytes) ? formatBytes(net.total_downloaded_bytes.value) : "--";
    const tu = avail(net.total_uploaded_bytes) ? formatBytes(net.total_uploaded_bytes.value) : "--";
    $("ov-net-sub").textContent = `Total ↓ ${td} / ↑ ${tu}`;
  }

  if (sto && sto.disks) {
    const r = avail(sto.total_read_bps) ? formatRate(sto.total_read_bps.value) : "N/A";
    const w = avail(sto.total_write_bps) ? formatRate(sto.total_write_bps.value) : "N/A";
    $("spec-disk-io").textContent = `R ${r} • W ${w}`;
    $("ov-disks").innerHTML = sto.disks.map((d) => {
      const fillClass = d.usage_pct >= 90 ? "danger" : d.usage_pct >= 75 ? "warn" : "";
      const dr = avail(d.read_bps) ? formatRate(d.read_bps.value) : "N/A";
      const dw = avail(d.write_bps) ? formatRate(d.write_bps.value) : "N/A";
      return `
        <div class="vol-item">
          <div class="vol-head">
            <span><strong>${d.letter}</strong> ${d.label || d.filesystem}<span class="kind-badge">${d.kind}</span></span>
            <span>${d.used_gib.toFixed(1)} / ${d.total_gib.toFixed(1)} GiB (${d.usage_pct.toFixed(1)}%)</span>
          </div>
          <div class="bar-track"><div class="bar-fill ${fillClass}" style="width:${d.usage_pct}%"></div></div>
          <div class="vol-meta"><span>Free: ${d.free_gib.toFixed(1)} GiB</span><span>R: ${dr} • W: ${dw}</span></div>
        </div>`;
    }).join("");
  }

  if (fps) {
    $("spec-fps-state").textContent = fps.capture_attached
      ? `${fps.current_fps.value} FPS (${fps.provider})`
      : "Unavailable (no capture hook attached)";
  }

  if (hist && drawCharts) {
    drawLineChart("chart-overview", [
      { data: hist.cpu_pct || [], color: "#3b82f6", fill: "rgba(59, 130, 246, 0.20)" },
      { data: hist.gpu_pct || [], color: "#818cf8", fill: "rgba(129, 140, 248, 0.14)" },
      { data: hist.ram_pct || [], color: "#22d3ee", fill: "rgba(34, 211, 238, 0.14)" },
    ], { fixedMax: 100, capacity: hist.capacity });
  }
}

function renderCpuView(snap, hist, drawCharts) {
  const cpu = snap.cpu;
  if (!cpu) return;
  $("cpu-total-pct").textContent = avail(cpu.usage_pct) ? `${cpu.usage_pct.value.toFixed(1)}%` : "Warming up";
  $("cpu-brand-short").textContent = cpu.brand;
  $("cpu-live-mhz").textContent = avail(cpu.frequency_mhz) ? `${Math.round(cpu.frequency_mhz.value)} MHz` : "Unavailable";
  $("cpu-base-mhz").textContent = avail(cpu.base_mhz) ? `Base: ${Math.round(cpu.base_mhz.value)} MHz` : "Base: Unavailable";
  $("cpu-topo").textContent = `${cpu.physical_cores}C / ${cpu.logical_threads}T`;
  if (avail(cpu.temperature_c)) {
    $("cpu-temp-val").textContent = `${cpu.temperature_c.value.toFixed(1)} °C`;
    $("cpu-temp-val").classList.remove("unavailable-text");
    $("cpu-temp-reason").textContent = "Windows ACPI Thermal Zone";
  } else {
    $("cpu-temp-val").textContent = "Unavailable";
    $("cpu-temp-val").classList.add("unavailable-text");
    $("cpu-temp-reason").textContent = (cpu.temperature_c && cpu.temperature_c.reason) || "Not exposed";
  }
  const perCore = cpu.per_core_pct || [];
  const coreMhz = cpu.core_mhz || [];
  $("cpu-cores-grid").innerHTML = perCore.map((pct, idx) => {
    const mhz = coreMhz[idx] ? ` • ${coreMhz[idx]} MHz` : "";
    const fillClass = pct >= 90 ? "danger" : pct >= 75 ? "warn" : "";
    return `
      <div class="core-row">
        <div class="core-top"><span class="core-name">Core ${idx}${mhz}</span><span class="core-val">${pct.toFixed(1)}%</span></div>
        <div class="bar-track"><div class="bar-fill ${fillClass}" style="width:${pct}%"></div></div>
      </div>`;
  }).join("");
  if (hist && drawCharts) {
    drawLineChart("chart-cpu", [{ data: hist.cpu_pct || [], color: "#3b82f6", fill: "rgba(59, 130, 246, 0.25)" }], { fixedMax: 100, capacity: hist.capacity });
  }
}

function renderGpuView(snap, hist, drawCharts) {
  const gpu = snap.gpu;
  if (!gpu || !gpu.primary) return;
  const g = gpu.primary;

  $("gpu-provider-tag").textContent = `${g.vendor} • ${g.provider}`;
  $("gpu-util-pct").textContent = avail(g.utilization_pct) ? `${g.utilization_pct.value.toFixed(1)}%` : "Unavailable";
  $("gpu-name-sub").textContent = g.name;

  if (avail(g.vram_used_mib) && avail(g.vram_total_mib)) {
    $("gpu-vram-val").textContent = `${Math.round(g.vram_used_mib.value)} / ${Math.round(g.vram_total_mib.value)} MiB`;
    $("gpu-vram-sub").textContent = avail(g.vram_pct) ? `${g.vram_pct.value.toFixed(1)}% allocated` : "";
  } else {
    $("gpu-vram-val").textContent = "Unavailable";
    $("gpu-vram-sub").textContent = g.vram_used_mib?.reason || "";
  }

  $("gpu-temp-val").textContent = avail(g.temperature_c) ? `${g.temperature_c.value.toFixed(1)} °C` : "Unavailable";
  $("gpu-clock-sub").textContent = avail(g.clock_mhz) ? `Graphics Clock: ${Math.round(g.clock_mhz.value)} MHz` : "Clock: Unavailable";

  if (avail(g.power_watts)) {
    $("gpu-power-val").textContent = `${g.power_watts.value.toFixed(1)} W`;
    $("gpu-power-val").classList.remove("unavailable-text");
    $("gpu-power-sub").textContent = "Real-time board power";
  } else {
    $("gpu-power-val").textContent = "Unavailable";
    $("gpu-power-val").classList.add("unavailable-text");
    $("gpu-power-sub").textContent = g.power_watts?.reason || "Not supported on this GPU";
  }

  $("gpu-table-body").innerHTML = (gpu.gpus || []).map((item) => {
    const load = avail(item.utilization_pct) ? `${item.utilization_pct.value.toFixed(1)}%` : '<span class="unavailable-text">Unavailable</span>';
    const vram = avail(item.vram_used_mib) && avail(item.vram_total_mib)
      ? `${Math.round(item.vram_used_mib.value)} / ${Math.round(item.vram_total_mib.value)} MiB`
      : (avail(item.vram_total_mib) ? `N/A / ${Math.round(item.vram_total_mib.value)} MiB` : '<span class="unavailable-text">Unavailable</span>');
    const temp = avail(item.temperature_c) ? `${Math.round(item.temperature_c.value)} °C` : '<span class="unavailable-text">Unavailable</span>';
    const clk = avail(item.clock_mhz) ? `${Math.round(item.clock_mhz.value)} MHz` : '<span class="unavailable-text">Unavailable</span>';
    const pwr = avail(item.power_watts) ? `${item.power_watts.value.toFixed(1)} W` : '<span class="unavailable-text">Unavailable</span>';
    return `
      <tr>
        <td><strong>${item.name}</strong></td>
        <td><span class="kind-badge">${item.vendor}</span></td>
        <td>${item.provider}</td>
        <td>${load}</td>
        <td>${vram}</td>
        <td>${temp}</td>
        <td>${clk}</td>
        <td>${pwr}</td>
      </tr>`;
  }).join("");

  if (hist && drawCharts) {
    drawLineChart("chart-gpu", [{ data: hist.gpu_pct || [], color: "#818cf8", fill: "rgba(129, 140, 248, 0.24)" }], { fixedMax: 100, capacity: hist.capacity });
  }
}

function renderMemoryView(snap, hist, drawCharts) {
  const mem = snap.memory;
  if (!mem || !mem.available) return;
  $("mem-used-gib").textContent = `${mem.used_gib.toFixed(2)} GiB`;
  $("mem-pct-sub").textContent = avail(mem.usage_pct) ? `${mem.usage_pct.value.toFixed(1)}% utilized` : "Unavailable";
  $("mem-avail-gib").textContent = `${mem.available_gib.toFixed(2)} GiB`;
  $("mem-total-gib").textContent = `${mem.total_gib.toFixed(2)} GiB`;
  $("mem-commit").textContent = `${mem.commit_used_gib.toFixed(1)} / ${mem.commit_total_gib.toFixed(1)} GiB`;
  if (hist && drawCharts) {
    drawLineChart("chart-ram", [{ data: hist.ram_pct || [], color: "#22d3ee", fill: "rgba(34, 211, 238, 0.22)" }], { fixedMax: 100, capacity: hist.capacity });
  }
}

function renderStorageView(snap, hist, drawCharts) {
  const sto = snap.storage;
  if (!sto) return;
  $("sto-read-now").textContent = avail(sto.total_read_bps) ? formatRate(sto.total_read_bps.value) : "Unavailable";
  $("sto-write-now").textContent = avail(sto.total_write_bps) ? formatRate(sto.total_write_bps.value) : "Unavailable";
  $("storage-table-body").innerHTML = (sto.disks || []).map((d) => {
    const r = avail(d.read_bps) ? formatRate(d.read_bps.value) : '<span class="unavailable-text">Unavailable</span>';
    const w = avail(d.write_bps) ? formatRate(d.write_bps.value) : '<span class="unavailable-text">Unavailable</span>';
    const fillClass = d.usage_pct >= 90 ? "danger" : d.usage_pct >= 75 ? "warn" : "";
    return `
      <tr>
        <td><strong>${d.letter}</strong> ${d.label || ""}</td>
        <td><span class="kind-badge">${d.kind}</span></td>
        <td>${d.filesystem}</td>
        <td>${d.used_gib.toFixed(1)} / ${d.total_gib.toFixed(1)} GiB<br/><span class="panel-desc">${d.free_gib.toFixed(1)} GiB free</span></td>
        <td style="min-width:130px"><div style="margin-bottom:4px">${d.usage_pct.toFixed(1)}%</div><div class="bar-track"><div class="bar-fill ${fillClass}" style="width:${d.usage_pct}%"></div></div></td>
        <td>${r}</td>
        <td>${w}</td>
      </tr>`;
  }).join("");
  if (hist && drawCharts) {
    drawLineChart("chart-disk", [
      { data: hist.disk_read_bps || [], color: "#3b82f6", fill: "rgba(59, 130, 246, 0.20)" },
      { data: hist.disk_write_bps || [], color: "#22d3ee", fill: "rgba(34, 211, 238, 0.16)" },
    ], { capacity: hist.capacity, formatY: (v) => (v >= 1048576 ? `${(v / 1048576).toFixed(1)}M` : `${Math.round(v / 1024)}K`) });
  }
}

function renderNetworkView(snap, hist, drawCharts) {
  const net = snap.network;
  if (!net || !net.available) return;

  const sel = $("net-iface-select");
  const ifaces = net.interfaces || [];
  const sig = ifaces.map((x) => `${x.id}:${x.status}`).join("|");
  if (sel.dataset.sig !== sig) {
    sel.dataset.sig = sig;
    sel.innerHTML = ifaces.map((x) =>
      `<option value="${x.id}">${x.name} (${x.status}${x.link_mbps ? `, ${x.link_mbps} Mbps` : ""})</option>`
    ).join("");
  }
  if (net.selected_id) sel.value = String(net.selected_id);

  $("net-down-now").textContent = avail(net.download_bps) ? formatRate(net.download_bps.value) : "Unavailable";
  $("net-up-now").textContent = avail(net.upload_bps) ? formatRate(net.upload_bps.value) : "Unavailable";
  $("net-total-down").textContent = avail(net.total_downloaded_bytes) ? formatBytes(net.total_downloaded_bytes.value) : "Unavailable";
  $("net-total-up").textContent = avail(net.total_uploaded_bytes) ? formatBytes(net.total_uploaded_bytes.value) : "Unavailable";

  if (hist && drawCharts) {
    drawLineChart("chart-net", [
      { data: hist.net_down_bps || [], color: "#22d3ee", fill: "rgba(34, 211, 238, 0.22)" },
      { data: hist.net_up_bps || [], color: "#3b82f6", fill: "rgba(59, 130, 246, 0.16)" },
    ], { capacity: hist.capacity, formatY: (v) => (v >= 1048576 ? `${(v / 1048576).toFixed(1)}M` : `${Math.round(v / 1024)}K`) });
  }
}

function syncChromeState(snap) {
  const gmActive = Boolean(snap.gaming && snap.gaming.active);
  const ovlVisible = Boolean(snap.overlay && snap.overlay.visible);

  document.body.classList.toggle("gaming-mode", gmActive);
  $("pill-gaming").classList.toggle("hidden", !gmActive);
  $("btn-gaming").classList.toggle("active", gmActive);
  $("btn-overlay").classList.toggle("active", ovlVisible);
  $("set-gaming").checked = gmActive;
  $("set-overlay").checked = ovlVisible;
  if (snap.overlay) {
    $("set-click-through").checked = Boolean(snap.overlay.click_through);
    $("ovl-show-cpu").checked = Boolean(snap.overlay.show_cpu);
    $("ovl-show-gpu").checked = Boolean(snap.overlay.show_gpu);
    $("ovl-show-ram").checked = Boolean(snap.overlay.show_ram);
    $("ovl-show-fps").checked = Boolean(snap.overlay.show_fps);
  }
  if (snap.tray) {
    $("set-startup").checked = Boolean(snap.tray.launch_on_startup);
  }
}

function renderActiveView() {
  if (!state.snapshot) return;
  const snap = state.snapshot;
  const hist = state.history;
  syncChromeState(snap);

  // In Gaming Mode, reduce chart redraws to every 3rd tick to save GPU/CPU overhead
  const gmActive = Boolean(snap.gaming && snap.gaming.active);
  const drawCharts = !gmActive || (state.tickCounter % 3 === 0);
  if ($("ov-chart-desc")) {
    $("ov-chart-desc").textContent = gmActive
      ? "Gaming Mode active — reduced chart redraw cadence"
      : "Bounded Astez RingBuffer time-series (0–100%)";
  }

  $("pill-interval").textContent = `${snap.effective_interval_ms || state.settings.poll_interval_ms} ms`;
  $("pill-uptime").textContent = `Uptime ${formatUptime(snap.uptime_ms)}`;
  $("worker-meta").textContent = `Interval: ${snap.effective_interval_ms || "--"}ms • Sample: ${snap.sample_duration_ms ?? "--"}ms`;

  if (state.activeView === "overview") renderOverview(snap, hist, drawCharts);
  else if (state.activeView === "cpu") renderCpuView(snap, hist, drawCharts);
  else if (state.activeView === "gpu") renderGpuView(snap, hist, drawCharts);
  else if (state.activeView === "memory") renderMemoryView(snap, hist, drawCharts);
  else if (state.activeView === "storage") renderStorageView(snap, hist, drawCharts);
  else if (state.activeView === "network") renderNetworkView(snap, hist, drawCharts);
}

async function fetchTick() {
  if (document.hidden) return;
  try {
    const [snapRes, histRes] = await Promise.all([fetch("/api/snapshot"), fetch("/api/history")]);
    if (!snapRes.ok || !histRes.ok) throw new Error("API error");
    state.snapshot = await snapRes.json();
    state.history = await histRes.json();
    state.tickCounter++;
    $("conn-dot").className = "status-dot ok";
    $("conn-label").textContent = "Astez Core Live";
    renderActiveView();
  } catch {
    $("conn-dot").className = "status-dot err";
    $("conn-label").textContent = "Disconnected";
  }
}

function schedulePolling() {
  if (state.timerId) clearInterval(state.timerId);
  const ms = Math.max(250, Number(state.settings.poll_interval_ms) || 1000);
  state.timerId = setInterval(fetchTick, ms);
}

function applySettingsToUi(cfg) {
  state.settings = cfg;
  document.body.setAttribute("data-theme", cfg.theme || "obsidian-cyan");
  $("set-interval").value = String(cfg.poll_interval_ms);
  $("set-history").value = String(cfg.history_capacity);
  $("set-reduce-min").checked = Boolean(cfg.reduce_when_minimized);
  $("set-min-interval").value = String(cfg.minimized_interval_ms);
  $("set-theme").value = cfg.theme || "obsidian-cyan";
  $("set-gaming").checked = Boolean(cfg.gaming_mode);
  $("set-overlay").checked = Boolean(cfg.overlay_enabled);
  $("set-click-through").checked = Boolean(cfg.overlay_click_through);
  $("set-opacity").value = String(cfg.overlay_opacity || 215);
  $("ovl-show-cpu").checked = Boolean(cfg.overlay_show_cpu);
  $("ovl-show-gpu").checked = Boolean(cfg.overlay_show_gpu);
  $("ovl-show-ram").checked = Boolean(cfg.overlay_show_ram);
  $("ovl-show-fps").checked = Boolean(cfg.overlay_show_fps);
  $("set-tray-mode").checked = Boolean(cfg.tray_mode);
  $("set-startup").checked = Boolean(cfg.launch_on_startup);
}

function flashSaved(msg = "Saved to config/settings.json") {
  $("settings-status").textContent = msg;
  setTimeout(() => { $("settings-status").textContent = ""; }, 2000);
}

async function postJson(url, payload) {
  const res = await fetch(url, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(payload),
  });
  return res.ok ? res.json() : null;
}

async function saveSettingsPatch(patch) {
  const updated = await postJson("/api/settings", patch);
  if (updated) {
    applySettingsToUi(updated);
    schedulePolling();
    flashSaved();
    fetchTick();
  }
}

function switchView(view) {
  state.activeView = view;
  document.querySelectorAll(".nav-item").forEach((b) => b.classList.toggle("active", b.getAttribute("data-view") === view));
  document.querySelectorAll(".view").forEach((v) => v.classList.toggle("active", v.id === `view-${view}`));
  const [title, sub] = VIEW_META[view] || ["GhostMonitor", ""];
  $("page-title").textContent = title;
  $("page-subtitle").textContent = sub;
  renderActiveView();
}

function bindEvents() {
  document.querySelectorAll(".nav-item").forEach((btn) => {
    btn.addEventListener("click", () => switchView(btn.getAttribute("data-view")));
  });

  $("btn-gaming").addEventListener("click", async () => {
    await postJson("/api/gaming", { toggle: true });
    fetchTick();
  });
  $("btn-overlay").addEventListener("click", async () => {
    await postJson("/api/overlay", { toggle_visible: true });
    fetchTick();
  });

  $("net-iface-select").addEventListener("change", async (e) => {
    await postJson("/api/network/select", { id: e.target.value });
    fetchTick();
  });

  $("set-interval").addEventListener("change", (e) => saveSettingsPatch({ poll_interval_ms: Number(e.target.value) }));
  $("set-history").addEventListener("change", (e) => saveSettingsPatch({ history_capacity: Number(e.target.value) }));
  $("set-reduce-min").addEventListener("change", (e) => saveSettingsPatch({ reduce_when_minimized: e.target.checked }));
  $("set-min-interval").addEventListener("change", (e) => saveSettingsPatch({ minimized_interval_ms: Number(e.target.value) }));
  $("set-theme").addEventListener("change", (e) => saveSettingsPatch({ theme: e.target.value }));
  $("set-tray-mode").addEventListener("change", (e) => saveSettingsPatch({ tray_mode: e.target.checked }));

  $("set-gaming").addEventListener("change", async (e) => {
    await postJson("/api/gaming", { active: e.target.checked });
    flashSaved("Gaming Mode updated");
    fetchTick();
  });
  $("set-overlay").addEventListener("change", async (e) => {
    await postJson("/api/overlay", { visible: e.target.checked });
    flashSaved("Overlay updated");
    fetchTick();
  });
  $("set-click-through").addEventListener("change", async (e) => {
    await postJson("/api/overlay", { click_through: e.target.checked });
    flashSaved("Click-Through updated");
    fetchTick();
  });
  $("set-opacity").addEventListener("change", async (e) => {
    await postJson("/api/overlay", { opacity: Number(e.target.value) });
    flashSaved("Overlay opacity saved");
  });
  for (const [elId, key] of [["ovl-show-cpu", "show_cpu"], ["ovl-show-gpu", "show_gpu"], ["ovl-show-ram", "show_ram"], ["ovl-show-fps", "show_fps"]]) {
    $(elId).addEventListener("change", async (e) => {
      await postJson("/api/overlay", { [key]: e.target.checked });
      flashSaved("HUD metrics saved");
    });
  }
  $("set-startup").addEventListener("change", async (e) => {
    const res = await postJson("/api/startup", { enabled: e.target.checked });
    if (res && res.ok) flashSaved(res.enabled ? "Windows startup enabled" : "Windows startup disabled");
    else flashSaved("Startup update failed");
  });

  document.addEventListener("visibilitychange", () => {
    const visible = !document.hidden;
    postJson("/api/visibility", { visible }).catch(() => {});
    if (visible) fetchTick();
  });

  window.addEventListener("resize", () => renderActiveView());
}

(async function init() {
  bindEvents();
  if (window.location.hash === "#settings") switchView("settings");
  try {
    const res = await fetch("/api/settings");
    if (res.ok) applySettingsToUi(await res.json());
  } catch {}
  await fetchTick();
  schedulePolling();
})();
