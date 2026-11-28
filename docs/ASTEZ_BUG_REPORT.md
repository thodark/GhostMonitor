# Astez (`.az`) / `vyloz 0.1.0` — Bug & DX Report

Báo cáo tổng hợp các bug thực tế, lệch giữa tài liệu và runtime, cùng các đề xuất cải thiện cho ngôn ngữ **Astez (`vyloz 0.1.0`)**, phát hiện trực tiếp trong quá trình xây dựng dự án thực tế **GhostMonitor** (17 module `.az`, 95 hàm, đa luồng `spawn`/`chan`, `http.serve`, `fs`, `json`, `os.exec`, `vyloz test`, `vyloz build --release`) trên Windows 10 x64.

---

## Tổng quan độ ưu tiên

| # | Mức độ | Phân hệ | Tóm tắt vấn đề | Ảnh hưởng code GhostMonitor nếu fix? |
| :-: | :--- | :--- | :--- | :--- |
| 1 | **High** | VM / Concurrency | `spawn()` không copy struct constructor của module import (`__mod_*__Type`) sang thread con + lỗi trong thread tách rời im lặng | **Không lỗi** (an toàn 100%) |
| 2 | **High** | Stdlib / Docs | Tên hàm & key thực tế trong VM khác `vyloz ai-prompt` / `AGENTS.md` | **Cần chú ý** (xem mục 8 bên dưới) |
| 3 | **Medium** | Parser | `E0103` trong block lambda nhiều lệnh nằm bên trong cặp ngoặc `spawn(() -> { ... })` | **Không lỗi** (an toàn 100%) |
| 4 | **Medium** | Type Checker | `E0301`/`E0303`: annotation `Map` và `List` không khớp với `Map<any, any>` / `List<any>` | **Không lỗi** (an toàn 100%) |
| 5 | **Medium** | Lexer | `E0001` khi file `.az` có UTF-8 BOM (`\uFEFF`) trên Windows | **Không lỗi** (an toàn 100%) |
| 6 | **Medium** | AOT / FFI | `extern "C"` phát sinh prototype đụng kiểu với `<windows.h>` khi `vyloz build` | **Không lỗi** (an toàn 100%) |
| 7 | **Medium** | Module / Test | File test trong `tests/` không thể import module trong `src/` | **Không lỗi** (an toàn 100%) |
| 8 | **Low** | AOT / Lexer | AOT chưa hỗ trợ `Map`/stdlib (`E0401`); chuỗi `$(...)` chưa cho lồng `"..."` | **Không lỗi** (an toàn 100%) |

---

## Chi tiết từng lỗi & cách tái hiện

### 1. [High] VM `spawn()` không copy struct constructor của module import sang thread con

- **Hiện tượng**:
  - Gọi **hàm** từ module import (`s.hello()`) bên trong `spawn(() -> ...)` chạy bình thường.
  - Tuy nhiên, nếu hàm được gọi bên trong `spawn()` khởi tạo một **`type` (struct)** định nghĩa ở module import khác, VM thread con báo lỗi `undefined variable` với tên đã mangle.
  - Ngoài ra, nếu không gọi `.join()` lên handle trả về từ `spawn()`, runtime error của thread con không in ra `stderr`, dẫn đến main thread chờ trên `chan.recv()` bị treo vô hạn (deadlock thầm lặng).
- **Lỗi quan sát được**:
  ```text
  runtime error: undefined variable `__mod_win32_bridge__Win32Bridge`
    in <main>
  ```
- **Minimal Repro**:
  ```astez
  // box.az
  pub type Box { v: i64 }
  pub fn make(v: i64) -> Box = Box(v)

  // main.az
  import box as b
  t := spawn(() -> {
      x := b.make(42)   // Lỗi: undefined variable `__mod_box__Box`
      x.v
  })
  print(t.join())
  ```
- **Gợi ý cách fix**:
  1. Khi `spawn()` clone global environment cho child VM, copy toàn bộ bảng symbol/constructor đã mangle (`__mod_*__TypeName`, struct descriptors, enum descriptors) hoặc chia sẻ bảng metadata module bất biến (`Arc<ModuleTable>`).
  2. Nếu thread con kết thúc với runtime error và `Task` bị drop mà chưa `.join()`, in cảnh báo lỗi ra `stderr` để tránh deadlock thầm lặng.

---

### 2. [High] Lệch tên API giữa Runtime VM và tài liệu `vyloz ai-prompt` / `AGENTS.md`

Kiểm tra trực tiếp bằng `.keys()` trên `vyloz 0.1.0`:

| Module | Tài liệu (`AGENTS.md` / `vyloz ai-prompt`) | Runtime VM thực tế (`vyloz 0.1.0`) |
| :--- | :--- | :--- |
| `time` | `time.now_ms()` | `["now", "ms", "sleep"]` (`time.ms()`) |
| `fs` | `fs.read(path)`, `fs.write(path, content)` | `["read_text", "write_text", "exists", "list_dir", "mkdir", "remove"]` |
| `os.exec` | Trả map `#{"status", "stdout", "stderr"}` | Trả map có keys `["code", "stdout", "stderr"]` (`"status"` trả về `nil`!) |
| `math` | `math.PI`, `math.pow`, `math.sin`, `math.cos` | `["pi", "e", "sqrt", "abs", "floor", "ceil", "min", "max"]` |

- **Gợi ý cách fix (khuyên dùng để KHÔNG phá vỡ code cũ)**:
  - **Phương án tốt nhất**: Giữ nguyên tên runtime hiện tại (`time.ms`, `fs.read_text`, `fs.write_text`, `os.exec -> "code"` — thực tế rõ nghĩa hơn!) và **bổ sung alias tương thích** (`time.now_ms`, `fs.read`, `fs.write`, `math.PI`, `math.pow`/`sin`/`cos`), đồng thời cập nhật lại `vyloz ai-prompt` và template `AGENTS.md` cho khớp 100%.

---

### 3. [Medium] Parser lỗi `E0103` với block lambda nhiều dòng bên trong cặp ngoặc `(...)`

- **Hiện tượng**: Khi viết một lambda block lớn trực tiếp làm đối số bên trong `spawn(() -> { ... })`, sau một biểu thức gọi hàm (`ready_ch.send(true)`), từ khóa `while` ở dòng tiếp theo báo lỗi thiếu newline hoặc `;`.
- **Lỗi quan sát được**:
  ```text
  error[E0103]: expected newline or ';' after statement, found 'while'
     --> src/main.az:211:9
      |
  211 |         while true {
      |         ^^^^^ unexpected token at end of statement
  ```
- **Nguyên nhân khả nghi**: Lexer có thể đang tắt việc phát sinh token `Newline` khi `paren_depth > 0` mà chưa dùng delimiter stack (`(` vs `{`) — nên khi mở `{` bên trong `(...)`, newline bên trong block `{ ... }` vẫn bị nuốt mất.
- **Gợi ý cách fix**: Dùng stack các dấu mở ngoặc (`Vec<Delim>`) trong lexer; chỉ bỏ qua newline khi đỉnh stack là `(` hoặc `[`, còn khi đỉnh stack là `{` thì vẫn emit `Newline` bình thường.

---

### 4. [Medium] Type Checker không đồng nhất `Map` với `Map<any, any>` (và `List` với `List<any>`)

- **Hiện tượng**: Viết signature kiểu `fn foo(m: Map) -> Map` (đúng như tài liệu `AGENTS.md` ghi `http.get(url) -> Map ! str`) bị báo lỗi type mismatch vì map literal `#{...}` có kiểu suy luận là `Map<any, any>` còn `Map` bị coi là nominal type khác.
- **Lỗi quan sát được**:
  ```text
  error[E0303]: function `__mod_sensor__available` body evaluates to `Map<any, any>`, expected `Map`
  error[E0301]: argument #1 type mismatch: expected `Map`, found `Map<any, any>`
  ```
- **Gợi ý cách fix**: Trong type resolver, map tên kiểu không tham số `Map` -> `Map<any, any>` và `List` -> `List<any>` (tương tự gradual typing).

---

### 5. [Medium] Lexer báo `E0001` khi file `.az` có UTF-8 BOM (`\uFEFF`)

- **Hiện tượng**: Trên Windows, PowerShell 5.1 (`Set-Content -Encoding UTF8`) và một số editor mặc định ghi thêm 3 byte UTF-8 BOM ở đầu file. `vyloz` báo lỗi ngay ký tự `1:1`.
- **Lỗi quan sát được**:
  ```text
  error[E0001]: unexpected character `﻿`
   --> probe.az:1:1
  ```
- **Gợi ý cách fix**: Khi đọc source file (hoặc đầu lexer), gọi `source.strip_prefix('\u{FEFF}')`.

---

### 6. [Medium] Native AOT `extern "C"` xung đột prototype với `<windows.h>`

- **Hiện tượng**: File C do `vyloz build --release` sinh ra đã `#include <windows.h>` sẵn ở phần runtime header. Khi khai báo `extern "C" fn GetTickCount64() -> i64`, compiler sinh thêm `extern int64_t GetTickCount64(void);` gây lỗi xung đột kiểu với `WINBASEAPI ULONGLONG WINAPI GetTickCount64(VOID);` của MinGW.
- **Lỗi quan sát được**:
  ```text
  error: conflicting types for 'GetTickCount64'; have 'int64_t(void)'
  note: previous declaration of 'GetTickCount64' with type 'ULONGLONG(void)'
  ```
- **Gợi ý cách fix**:
  - Bổ sung kiểu số nguyên không dấu (`u32`, `u64`, `usize`) và gọi quy ước `extern "system"` / `WINAPI` cho FFI Windows.
  - Hoặc không emit lại `extern` cho các hàm Win32 đã có sẵn hoặc tách phần `#include <windows.h>` vào file/scope runtime riêng không làm ô nhiễm namespace người dùng.

---

### 7. [Medium] Giới hạn import giữa `tests/` và `src/` khi dùng `vyloz test`

- **Hiện tượng**:
  - `vyloz test` (không tham số) mặc định chỉ quét thư mục `tests/`.
  - Tuy nhiên `import` chỉ chấp nhận identifier (`import ../src/cpu` báo `E0101: expected identifier for module name, found '..'`).
  - Hệ quả: file test trong `tests/` không thể import trực tiếp module trong `src/` để viết unit test (phải đặt unit test trong `src/*_test.az` và chạy `vyloz test src`).
- **Gợi ý cách fix**:
  - Khi chạy trong project có `az.toml`, cho phép `import` tìm fallback từ thư mục `src/` của project root (ví dụ `import cpu as c` từ `tests/cpu_test.az`), HOẶC cho `vyloz test` quét cả `src/**/*_test.az` lẫn `tests/**/*_test.az`.

---

### 8. [Low] Các cải thiện DX thêm cho các phiên bản sau

- **Native AOT parity (`E0401`)**: Hiện `vyloz build --release` tạo binary `-O3` cực gọn (~55 KB!), rất ấn tượng; nếu mở rộng hạ tầng C runtime cho `Map`, `json`, `fs`, `os.exec`, `http` thì các app như GhostMonitor sẽ biên dịch thẳng thành 1 file `.exe` native duy nhất mà không cần VM!
- **String interpolation**: Hỗ trợ chuỗi có dấu `"` bên trong `$(...)` (ví dụ `"val=$(m[\"k\"])"` hoặc `"$(float(\"12.3\"))"`).

---

## Trả lời: Nếu fix ngôn ngữ Astez, code GhostMonitor hiện tại có bị lỗi không?

- **7/8 mục sửa lỗi (mục 1, 3, 4, 5, 6, 7, 8)**: **HOÀN TOÀN KHÔNG làm lỗi GhostMonitor!**
  - Code GhostMonitor hiện tại được viết theo chuẩn Astez sạch, không lợi dụng bug nào (Actor chạy main thread, hàm tách gọn thay vì lambda khổng lồ, file UTF-8 không BOM, gradual typing hợp lệ). Khi bạn fix các lỗi trên, GhostMonitor vẫn chạy pass 100% và còn mở khóa thêm khả năng mở rộng (ví dụ sau này có thể gọi struct trong `spawn` hoặc compile AOT native).
- **Duy nhất Mục 2 (tên hàm Stdlib)**:
  - Nếu bạn **giữ tên runtime hiện tại** (`time.ms`, `fs.read_text`, `fs.write_text`, `os.exec -> "code"`) và **thêm alias** + cập nhật lại tài liệu -> **GhostMonitor KHÔNG lỗi gì hết (0 sửa đổi)**.
  - Chỉ khi bạn **xóa/đổi tên trực tiếp** các hàm `time.ms`, `fs.read_text`, `fs.write_text` hoặc xóa key `"code"` của `os.exec` mà không giữ alias, thì mới cần đổi lại tên hàm ở đúng 6 chỗ trong GhostMonitor (`logger.az`, `main.az`, `settings/mod.az`, `server/mod.az`, `win32_bridge.az`, `tests/integration_test.az`).
