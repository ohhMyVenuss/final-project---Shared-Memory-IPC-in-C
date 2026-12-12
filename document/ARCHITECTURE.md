# Kiến trúc hệ thống Shared Memory IPC (`ARCHITECTURE.md`)

Tài liệu này mô tả thiết kế kỹ thuật chi tiết của dự án **Processes Communication via Shared Memory** cài đặt bằng ngôn ngữ C trên hệ điều hành **NetBSD 10.1**.

---

## 1. Tổng quan cơ chế POSIX Shared Memory

Khác với Pipe hay Message Queue (dữ liệu phải sao chép qua không gian nhân Kernel hai lần: *User Space → Kernel Space → User Space*), **Shared Memory** cho phép hai tiến trình ánh xạ (map) cùng một vùng trang nhớ vật lý vào không gian địa chỉ ảo (Virtual Address Space) của riêng mình thông qua `shm_open(3)` và `mmap(2)`.

```text
+-----------------------+                       +-----------------------+
|   Process A (Writer)  |                       |   Process B (Reader)  |
|   PID: e.g. 1021      |                       |   PID: e.g. 1022      |
|                       |                       |                       |
|  Virtual Addr Space   |                       |  Virtual Addr Space   |
|  [shm_segment_t *seg] |                       |  [shm_segment_t *seg] |
+-----------+-----------+                       +-----------+-----------+
            |                                               |
            | mmap(MAP_SHARED)                              | mmap(MAP_SHARED)
            v                                               v
+-----------------------------------------------------------------------+
|             Kernel / Shared Physical Memory ("/<prefix>_shm")         |
|  +-----------------------------------------------------------------+  |
|  | Header: magic (0x53484D31), version, creator_pid, shutdown_flag |  |
|  +-----------------------------------------------------------------+  |
|  | req_ring (16 slots): Process A ---> Process B                   |  |
|  +-----------------------------------------------------------------+  |
|  | ack_ring (16 slots): Process B ---> Process A                   |  |
|  +-----------------------------------------------------------------+  |
+-----------------------------------------------------------------------+
            ^                                               ^
            | POSIX Named Semaphores (-lrt -pthread)        |
            +--- /<prefix>_re, _rf, _rm (Request Triad) ----+
            +--- /<prefix>_ae, _af, _am (Reply/ACK Triad) --+
```

---

## 2. Cấu trúc dữ liệu trong Shared Memory (`include/shm_ipc.h`)

### 2.1. Header & Quản lý trạng thái (`shm_segment_t`)
- **`magic` (`0x53484D31U` - `"SHM1"`):** Được ghi cuối cùng bằng `__atomic_store_n(..., __ATOMIC_RELEASE)` sau khi quá trình khởi tạo bộ nhớ và semaphore hoàn tất, giúp tiến trình mở sau (`shm_channel_open`) không bao giờ đọc phải vùng nhớ chưa khởi tạo.
- **`version` (`1`):** Kiểm tra tính tương thích phiên bản giao thức giữa hai tiến trình.
- **`creator_pid`:** Lưu PID của tiến trình tạo kênh phục vụ chẩn đoán và log.
- **`shutdown_flag` (`volatile sig_atomic_t`):** Cờ phối hợp dừng khẩn cấp giữa các tiến trình khi có tín hiệu `SIGINT`/`SIGTERM`.

### 2.2. Cấu trúc thông điệp (`shm_message_t`)
Mỗi slot trong ring buffer chứa một cấu trúc kích thước cố định:

| Trường | Kiểu dữ liệu | Kích thước | Mục đích |
| :--- | :--- | :--- | :--- |
| `seq` | `uint32_t` | 4 bytes | Số thứ tự tăng dần để kiểm tra mất gói / sai thứ tự |
| `sender_pid` | `int32_t` | 4 bytes | PID của tiến trình gửi |
| `type` | `uint32_t` | 4 bytes | Loại gói: `MSG_DATA (1)`, `MSG_PING (2)`, `MSG_ACK (3)`, `MSG_QUIT (4)` |
| `length` | `uint32_t` | 4 bytes | Độ dài thực của payload (`0 .. SHM_MAX_PAYLOAD - 1`) |
| `checksum` | `uint32_t` | 4 bytes | Mã kiểm tra **IEEE 802.3 CRC32** bảo vệ toàn vẹn header + payload |
| `timestamp_ns` | `uint64_t` | 8 bytes | Mốc thời gian `CLOCK_REALTIME` (nanosecond) lúc gửi |
| `payload` | `char[256]` | 256 bytes | Dữ liệu thông điệp kết thúc bằng ký tự `\0` |

### 2.3. Hàng đợi vòng kép (`req_ring` và `ack_ring`)
Mỗi `shm_ring_t` chứa `SHM_RING_CAPACITY = 16` phần tử `shm_message_t`, chỉ số ghi `head`, chỉ số đọc `tail` và biến đếm `count`. Khi `head` hoặc `tail` đạt `16`, chỉ số quay vòng về `0` bằng phép toán `(idx + 1U) % SHM_RING_CAPACITY`.

---

## 3. Cơ chế đồng bộ hóa và tránh Race Condition

Dự án sử dụng **mô hình Producer–Consumer chuẩn với 3 POSIX Named Semaphores cho mỗi hướng**:

| Semaphore | Giá trị khởi tạo | Vai trò |
| :--- | :--- | :--- |
| `/<prefix>_re` / `_ae` (`empty`) | `SHM_RING_CAPACITY` (`16`) | Đếm số slot trống khả dụng. Tiến trình gửi phải `sem_wait(empty)` trước khi ghi. |
| `/<prefix>_rf` / `_af` (`full`) | `0` | Đếm số thông điệp sẵn sàng đọc. Tiến trình nhận phải `sem_wait(full)` trước khi đọc. |
| `/<prefix>_rm` / `_am` (`mutex`) | `1` | Đảm bảo loại trừ tương hỗ (mutual exclusion) khi cập nhật `head`, `tail`, `count` và slot. |

### Thứ tự khóa chống Deadlock
- **Gửi (`shm_channel_send`):**
  1. `ipc_sem_wait_ms(sem_empty, timeout_ms, ...)` *(Chờ có chỗ trống trước)*
  2. `ipc_sem_wait_ms(sem_mutex, -1, ...)` *(Giữ khóa mutex chỉ trong thao tác bộ nhớ rất ngắn)*
  3. Ghi vào `ring->slots[ring->head]`, tính CRC32, cập nhật `head` & `count`.
  4. `sem_post(sem_mutex)` → `sem_post(sem_full)`.
- **Nhận (`shm_channel_recv`):**
  1. `ipc_sem_wait_ms(sem_full, timeout_ms, ...)` *(Chờ có dữ liệu trước)*
  2. `ipc_sem_wait_ms(sem_mutex, -1, ...)`
  3. Đọc từ `ring->slots[ring->tail]`, cập nhật `tail` & `count`.
  4. `sem_post(sem_mutex)` → `sem_post(sem_empty)`.
  5. Kiểm tra CRC32; nếu không khớp trả về `SHM_ERR_CHECKSUM`.

> **Lưu ý thiết kế:** Việc luôn acquire semaphore đếm (`empty` hoặc `full`) **trước** semaphore `mutex` đảm bảo không bao giờ xảy ra deadlock giữa tiến trình gửi và tiến trình nhận giữ `mutex` chờ nhau.

---

## 4. Quy trình khởi tạo an toàn và Dọn dẹp tài nguyên

1. **Khởi tạo phía Reader (`shm_channel_open`):** Khi `shm_reader` chạy trước `shm_writer`, `shm_channel_open` hỗ trợ cơ chế polling với bước nghỉ 50 ms lên đến `timeout_ms` để chờ:
   - `shm_open` thành công (`ENOENT` biến mất).
   - `fstat` xác nhận kích thước vùng nhớ đủ `sizeof(shm_segment_t)` (tránh race condition giữa `shm_open` và `ftruncate` của Writer).
   - `__atomic_load_n(&seg->magic, __ATOMIC_ACQUIRE) == SHM_IPC_MAGIC`.
   - Tất cả 6 named semaphores đã được `sem_open` xong.
2. **Đánh thức khi tắt đột ngột (`shm_channel_request_shutdown`):**
   - Đặt `seg->shutdown_flag = 1`.
   - Gọi `sem_post` lên cả `req_empty`, `req_full`, `ack_empty`, `ack_full` để mọi tiến trình đang ngủ trong `sem_wait`/`sem_timedwait` lập tức tỉnh dậy và trả về `SHM_ERR_SHUTDOWN` thay vì treo vĩnh viễn.
3. **Dọn dẹp (`shm_channel_close` & `shm_channel_destroy`):**
   - `munmap`, `sem_close` giải phóng tài nguyên ở cấp độ từng tiến trình.
   - `shm_unlink` và `sem_unlink` gỡ bỏ tên đối tượng IPC khỏi hệ thống nhân NetBSD.
