# Processes Communication via Shared Memory (POSIX IPC in C)

Dự án **Shared Memory IPC in C** minh họa đầy đủ và an toàn cơ chế giao tiếp liên tiến trình (Inter-Process Communication — IPC) thông qua **POSIX Shared Memory** (`shm_open`, `ftruncate`, `mmap`, `munmap`, `shm_unlink`) kết hợp đồng bộ hóa bằng **POSIX Named Semaphores** (`sem_open`, `sem_wait`, `sem_timedwait`, `sem_post`, `sem_close`, `sem_unlink`) trên hệ điều hành **NetBSD 10.1** (và tương thích các hệ thống POSIX/UNIX).

- **Repository:** [https://github.com/ohhMyVenuss/final-project---Shared-Memory-IPC-in-C.git](https://github.com/ohhMyVenuss/final-project---Shared-Memory-IPC-in-C.git)
- **Môi trường phát triển & kiểm thử:** NetBSD 10.1 (`amd64`), GCC 10.5.0 (`-std=c99 -Wall -Wextra -Werror -pedantic`), POSIX Real-time Library (`-lrt -pthread`).

---

## 1. Tính năng nổi bật

- **Cấu trúc phân tầng Modular (`.c` / `.h`):** Tách biệt rõ ràng tầng giao thức (`include/`), tầng lõi kênh bộ nhớ dùng chung (`src/shm_channel.c`, `src/ipc_utils.c`), tầng ứng dụng (`shm_writer`, `shm_reader`, `shm_fork_demo`) và tầng kiểm thử (`tests/`).
- **Hai mô hình tiến trình thực tế:**
  1. **Hai tiến trình độc lập (`shm_writer` & `shm_reader`):** Khởi chạy tách biệt từ 2 terminal hoặc tiến trình nền, giao tiếp một chiều hoặc **hai chiều (Request–ACK)**.
  2. **Tiến trình Cha–Con (`shm_fork_demo`):** Tạo bằng `fork(2)` và đồng bộ kết thúc bằng `waitpid(2)`, đo thời gian khứ hồi (Round-Trip Time — RTT) tính bằng micro-giây (`us`).
- **Hàng đợi vòng hữu hạn (Bounded Ring Buffer) kép trong Shared Memory:**
  - `req_ring` (16 slot × 256-byte payload): Tiến trình gửi (`Writer`) → Tiến trình nhận (`Reader`).
  - `ack_ring` (16 slot × 256-byte payload): Tiến trình nhận (`Reader`) → Tiến trình gửi (`Writer`).
  - Mỗi hướng được bảo vệ bởi bộ 3 semaphore POSIX chuẩn mực (`empty`, `full`, `mutex`), hoàn toàn không busy-wait và không race condition.
- **Kiểm tra toàn vẹn dữ liệu bằng CRC32:** Mỗi thông điệp (`shm_message_t`) chứa số thứ tự `seq`, `sender_pid`, loại thông điệp (`DATA`, `PING`, `ACK`, `QUIT`), timestamp nanosecond và mã kiểm tra **IEEE 802.3 CRC32**.
- **Xử lý lỗi & tín hiệu an toàn:** Xử lý `EINTR`, timeout bằng `sem_timedwait`, cờ tắt đồng bộ `shutdown_flag`, bắt tín hiệu `SIGINT`/`SIGTERM` qua `sigaction` (không đặt `SA_RESTART`) và tự động dọn dẹp (`shm_unlink`, `sem_unlink`).

---

## 2. Cấu trúc thư mục dự án

```text
final project - Shared Memory IPC in C/
├── Makefile                    # Biên dịch và chạy kiểm thử tự động (BSD make & GNU make)
├── .gitignore                  # Loại trừ file nhị phân, object (.o), core dumps
├── README.md                   # Tài liệu tổng quan, hướng dẫn build/run/test
├── include/
│   ├── shm_ipc.h               # Định nghĩa cấu trúc segment, ring buffer, API kênh IPC
│   └── ipc_utils.h             # Khai báo CRC32, đồng hồ ns, sem_wait timeout, signal, sanitize
├── src/
│   ├── shm_channel.c           # Cài đặt vòng đời kênh shared memory và send/recv đồng bộ
│   ├── ipc_utils.c             # Cài đặt CRC32, timestamp, sem_timedwait, sigaction
│   ├── writer.c                # Chương trình shm_writer (Process A - Producer/Sender)
│   ├── reader.c                # Chương trình shm_reader (Process B - Consumer/Receiver)
│   └── demo_fork.c             # Chương trình shm_fork_demo (Parent <-> Child qua fork)
├── tests/
│   ├── test_unit.c             # 9 unit & concurrency stress tests viết bằng C
│   └── run_tests.sh            # Bộ kiểm thử End-to-End tự động (9 kịch bản)
└── document/
    ├── ARCHITECTURE.md         # Tài liệu thiết kế kiến trúc, bộ nhớ và đồng bộ hóa
    ├── USER_GUIDE.md           # Hướng dẫn sử dụng chi tiết các chế độ chạy & cờ lệnh
    └── TESTING.md              # Báo cáo chiến lược kiểm thử và kết quả chạy thực tế
```

---

## 3. Hướng dẫn biên dịch (Build)

### Yêu cầu hệ thống
- Hệ điều hành POSIX/UNIX (đã kiểm thử trực tiếp trên **NetBSD 10.1**).
- Trình biên dịch `gcc` hoặc `cc` hỗ trợ chuẩn C99 và thư viện `-lrt -pthread`.
- Công cụ `make` (hỗ trợ cả NetBSD `make` và GNU `make`).

### Các lệnh biên dịch
```sh
# Biên dịch tất cả 4 file thực thi: shm_writer, shm_reader, shm_fork_demo, test_ipc
make

# Dọn dẹp file biên dịch (.o và binary)
make clean

# Biên dịch lại từ đầu và chạy toàn bộ bộ kiểm thử tự động
make clean && make && make test
```

---

## 4. Hướng dẫn chạy nhanh (Quick Start)

### Cách 1: Chạy minh họa Parent–Child bằng 1 lệnh (`shm_fork_demo`)
```sh
./shm_fork_demo -n 10
```
Tiến trình cha sẽ tạo vùng nhớ dùng chung, `fork()` ra tiến trình con, trao đổi 10 cặp thông điệp `DATA` ↔ `ACK` hai chiều, kiểm tra CRC32 và hiển thị RTT trung bình.

### Cách 2: Chạy 2 tiến trình độc lập giao tiếp một chiều (Unidirectional)
**Terminal 1 (Reader chờ kết nối trước hoặc chạy sau đều được):**
```sh
./shm_reader -w 10000
```
**Terminal 2 (Writer gửi 5 thông điệp):**
```sh
./shm_writer -n 5 -d 200
```

### Cách 3: Chạy 2 tiến trình độc lập giao tiếp hai chiều Request–ACK (`-b`)
**Terminal 1 (Reader nhận và phản hồi ACK):**
```sh
./shm_reader -b -w 15000
```
**Terminal 2 (Writer gửi và đo RTT từ ACK của Reader):**
```sh
./shm_writer -b -n 10 -d 100
```

### Cách 4: Chế độ chat tương tác từ bàn phím (`-i`)
**Terminal 1:**
```sh
./shm_reader -b -w 30000
```
**Terminal 2:**
```sh
./shm_writer -b -i
```
Nhập từng dòng văn bản và nhấn `Enter`; gõ `quit` hoặc `Ctrl+D` để kết thúc an toàn.

---

## 5. Kiểm thử (Testing)

Chạy toàn bộ Unit Test bằng C và End-to-End Integration Test:
```sh
make test
```
Hoặc chạy riêng từng phần:
```sh
./test_ipc             # Chạy 9 C Unit & Stress Tests (bao gồm 500 msg streaming + 200 ping-pong)
./tests/run_tests.sh   # Chạy đầy đủ 9 kịch bản End-to-End
```
Kết quả thực tế trên **NetBSD 10.1**: **9/9 C Unit Tests PASS** và **9/9 End-to-End Tests PASS**.

---

## 6. Tài liệu chi tiết (`document/`)

Toàn bộ tài liệu kỹ thuật được lưu trong thư mục [`document/`](./document):
- [`document/ARCHITECTURE.md`](./document/ARCHITECTURE.md): Kiến trúc hệ thống, cấu trúc `shm_segment_t`, cơ chế vòng đệm (ring buffer), đồng bộ semaphore, CRC32 và xử lý tín hiệu.
- [`document/USER_GUIDE.md`](./document/USER_GUIDE.md): Hướng dẫn chi tiết tất cả tham số dòng lệnh và các kịch bản thực hành trên NetBSD.
- [`document/TESTING.md`](./document/TESTING.md): Mô tả chi tiết các test case kiểm thử và nhật ký kết quả đã chạy trên NetBSD 10.1.
