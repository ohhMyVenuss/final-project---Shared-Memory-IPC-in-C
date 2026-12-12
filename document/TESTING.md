# Tài liệu Kiểm thử và Kết quả Thực thi (`TESTING.md`)

Tài liệu này mô tả chiến lược kiểm thử, danh sách các bộ kiểm thử tự động (Unit Tests, Concurrency Stress Tests, End-to-End Integration Tests) và kết quả chạy thực tế trên hệ điều hành **NetBSD 10.1 (`amd64`)**.

---

## 1. Môi trường kiểm thử thực tế

- **Hệ điều hành:** `NetBSD apue 10.1 NetBSD 10.1 (GENERIC) amd64`
- **Trình biên dịch:** `gcc (nb3 20231008) 10.5.0`
- **Cờ biên dịch nghiêm ngặt:** `-Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -O2 -g`
- **Thư viện liên kết:** `-lrt -pthread`

Tất cả mã nguồn biên dịch hoàn toàn sạch, **0 cảnh báo (0 warnings)** và **0 lỗi (0 errors)**.

---

## 2. Cấu trúc hệ thống kiểm thử

Hệ thống kiểm thử gồm hai tầng độc lập được tích hợp trực tiếp vào lệnh `make test`:

1. **Tầng 1 — C Unit & Concurrency Stress Tests (`tests/test_unit.c` → `test_ipc`):** Kiểm thử trực tiếp từng hàm lõi ở mức C API, ring buffer wrap-around, kiểm tra toàn vẹn CRC32, đánh thức khi tắt khẩn cấp, và kiểm thử tải cao giữa hai tiến trình `fork()`.
2. **Tầng 2 — End-to-End Shell Suite (`tests/run_tests.sh`):** Kiểm thử toàn bộ các file thực thi (`shm_writer`, `shm_reader`, `shm_fork_demo`, `test_ipc`) qua các kịch bản dòng lệnh thực tế, xử lý tín hiệu `SIGTERM`, xử lý lỗi âm (negative tests) và dọn dẹp tài nguyên POSIX IPC.

---

## 3. Chi tiết các ca kiểm thử đã triển khai và thực thi

### 3.1. Bộ C Unit & Concurrency Stress Tests (`9/9 PASSED`)

| STT | Tên hàm kiểm thử | Mục tiêu & Kịch bản kiểm tra | Kết quả |
| :---: | :--- | :--- | :---: |
| 1 | `test_prefix_sanitization` | Kiểm tra hàm `ipc_sanitize_prefix()`: loại bỏ `/` ở đầu, chấp nhận `[A-Za-z0-9_-]`, từ chối chuỗi rỗng, dấu `/`, khoảng trắng hoặc `NULL`. | **PASS** |
| 2 | `test_crc32_and_message_checksum` | Kiểm tra `ipc_crc32("123456789")` khớp chuẩn IEEE 802.3 (`0xCBF43926`) và `shm_message_checksum()` phát hiện khi payload bị sửa 1 ký tự. | **PASS** |
| 3 | `test_channel_lifecycle` | Kiểm tra `shm_channel_create()`, `shm_channel_open()`, xác thực `magic` (`0x53484D31`), `version` (`1`), `creator_pid`, đóng handle và `shm_channel_destroy()`. Xác nhận mở lại kênh đã hủy trả về lỗi. | **PASS** |
| 4 | `test_ring_wraparound_fifo` | Nạp đầy ring buffer (`SHM_RING_CAPACITY = 16`), xác nhận lần gửi thứ 17 trả về `SHM_ERR_TIMEOUT`, đọc 8 gói, gửi tiếp 8 gói ép `head` quay vòng qua chỉ số 0, sau đó đọc hết 16 gói để kiểm chứng đúng thứ tự FIFO. | **PASS** |
| 5 | `test_empty_recv_timeout` | Kiểm tra `shm_channel_recv()` trên hàng đợi rỗng với `timeout_ms = 0` và `timeout_ms = 80` trả về chính xác `SHM_ERR_TIMEOUT`. | **PASS** |
| 6 | `test_corrupt_payload_detection` | Ghi 1 thông điệp vào shared memory, cố tình thay đổi byte đầu trong `req_ring.slots[0].payload[0]` để mô phỏng lỗi bộ nhớ, xác nhận `shm_channel_recv()` phát hiện và trả về `SHM_ERR_CHECKSUM`. | **PASS** |
| 7 | `test_shutdown_wakeup` | Dùng `fork()` tạo tiến trình con đang ngủ vô hạn trong `shm_channel_recv(..., -1)`. Tiến trình cha gọi `shm_channel_request_shutdown()`; xác nhận tiến trình con thức dậy ngay lập tức và nhận `SHM_ERR_SHUTDOWN`. | **PASS** |
| 8 | `test_multiprocess_streaming_stress` | Hai tiến trình `fork()` truyền liên tục **500 thông điệp** (vượt gấp 31 lần dung lượng ring buffer `16`) để ép kiểm tra backpressure của semaphore `empty`/`full`, xác thực tuần tự `seq = 1..500`, nội dung và CRC32 ở tiến trình con rồi gửi `STREAM_OK_500`. | **PASS** |
| 9 | `test_multiprocess_bidirectional_stress` | Hai tiến trình `fork()` trao đổi hai chiều **200 cặp Request–ACK** liên tiếp (tổng 400 thông điệp qua cả `req_ring` và `ack_ring`), kiểm tra `sender_pid`, `seq`, payload và CRC32 cho cả hai chiều. | **PASS** |

---

### 3.2. Bộ kiểm thử End-to-End Integration (`9/9 PASSED`)

| STT | Nhóm kiểm thử | Kịch bản thực thi | Kết quả |
| :---: | :--- | :--- | :---: |
| 1 | C Unit & Stress Suite | Thực thi `./test_ipc` (9 test con). | **PASS** |
| 2 | Parent–Child `fork()` Demo | Chạy `./shm_fork_demo -n 20`, kiểm tra đủ 20 thông điệp được trao đổi hai chiều và Child báo `20/20 messages acknowledged`. | **PASS** |
| 3 | Unidirectional (Sequential) | Chạy `./shm_writer -n 5` trước rồi chạy `./shm_reader -w 2000` sau; xác nhận nhận đủ `Total DATA messages: 5, CRC errors: 0`. | **PASS** |
| 4 | Concurrent Bidirectional (`-b`) | Chạy song song `./shm_reader -b -w 5000` và `./shm_writer -b -n 25`; xác nhận Writer nhận đủ 25 `<- ACK seq=` và Reader ghi nhận `Total DATA messages: 25, CRC errors: 0`. | **PASS** |
| 5 | Single Message Mode (`-m`) | Chạy `./shm_writer -m "Hello from NetBSD IPC!"` và `./shm_reader`, xác minh đúng nội dung. | **PASS** |
| 6 | Interactive Stdin Mode (`-i`) | Đưa chuỗi nhiều dòng kết thúc bằng `quit` vào `stdin` của `./shm_writer -i`, xác nhận `./shm_reader` nhận đủ toàn bộ thông điệp. | **PASS** |
| 7 | Missing Channel Timeout | Chạy `./shm_reader -p <missing> -w 150`, xác nhận thoát sạch với exit code khác 0 (`exit=1`) thay vì treo hoặc crash. | **PASS** |
| 8 | Unsafe Prefix Rejection | Chạy `./shm_writer -p "bad/prefix"`, xác nhận từ chối tiền tố chứa `/` (`exit=1`). | **PASS** |
| 9 | Signal Handling (`SIGTERM`) | Khởi chạy `./shm_writer -n 100 -d 50`, gửi tín hiệu `kill -TERM`, xác nhận Writer in thông báo dừng an toàn và tự động hủy liên kết (unlink) vùng nhớ dùng chung. | **PASS** |

---

## 4. Nhật ký kết quả chạy thực tế trên NetBSD 10.1

### 4.1. Kết quả chạy `make clean && make && make test`

```text
rm -f shm_writer shm_reader shm_fork_demo test_ipc src/*.o tests/*.o *.core
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c src/ipc_utils.c -o src/ipc_utils.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c src/shm_channel.c -o src/shm_channel.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c src/writer.c -o src/writer.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g src/ipc_utils.o src/shm_channel.o src/writer.o -o shm_writer -lrt -pthread
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c src/reader.c -o src/reader.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g src/ipc_utils.o src/shm_channel.o src/reader.o -o shm_reader -lrt -pthread
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c src/demo_fork.c -o src/demo_fork.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g src/ipc_utils.o src/shm_channel.o src/demo_fork.o -o shm_fork_demo -lrt -pthread
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g -c tests/test_unit.c -o tests/test_unit.o
cc -Wall -Wextra -Werror -pedantic -std=c99 -D_NETBSD_SOURCE -D_POSIX_C_SOURCE=200809L -Iinclude -O2 -g src/ipc_utils.o src/shm_channel.o tests/test_unit.o -o test_ipc -lrt -pthread
==================================================
   Shared Memory IPC - End-to-End Test Suite      
==================================================
--- Step 1: C Unit & Concurrency Tests ---
==================================================
   Shared Memory IPC - C Unit & Stress Test Suite 
==================================================
[RUN ] test_prefix_sanitization...
[PASS] test_prefix_sanitization
[RUN ] test_crc32_and_message_checksum...
[PASS] test_crc32_and_message_checksum
[RUN ] test_channel_lifecycle...
[PASS] test_channel_lifecycle
[RUN ] test_ring_wraparound_fifo...
[PASS] test_ring_wraparound_fifo
[RUN ] test_empty_recv_timeout...
[PASS] test_empty_recv_timeout
[RUN ] test_corrupt_payload_detection...
[PASS] test_corrupt_payload_detection
[RUN ] test_shutdown_wakeup...
[PASS] test_shutdown_wakeup
[RUN ] test_multiprocess_streaming_stress...
[PASS] test_multiprocess_streaming_stress
[RUN ] test_multiprocess_bidirectional_stress...
[PASS] test_multiprocess_bidirectional_stress
==================================================
Unit Test Summary: 9 PASSED, 0 FAILED
==================================================
[PASS] C Unit & Concurrency Stress Suite (9/9)
--- Step 2: Fork Parent-Child Bidirectional Demo ---
[PASS] shm_fork_demo exchanged 20 bidirectional messages
--- Step 3: Unidirectional Independent Processes (Sequential) ---
[PASS] Sequential shm_writer -> shm_reader (5 messages, 0 CRC errors)
--- Step 4: Concurrent Bidirectional Request-ACK ---
[PASS] Concurrent bidirectional shm_writer <-> shm_reader (25 REQ + ACKs)
--- Step 5: Single Message Mode (-m) ---
[PASS] Single message delivery (-m)
--- Step 6: Interactive Pipe Mode (-i) ---
[PASS] Interactive stdin mode (-i) with 'quit' termination
--- Step 7: Error Handling & Negative Tests ---
[PASS] Reader fails cleanly when channel does not exist (exit=1)
[PASS] Writer rejects unsafe prefix with '/' (exit=1)
--- Step 8: Signal Handling (SIGTERM) & Resource Cleanup ---
[PASS] Writer handles SIGTERM gracefully and unlinks shared memory
==================================================
End-to-End Test Summary: 9 PASSED, 0 FAILED
==================================================
ALL END-TO-END TESTS PASSED!
```

### 4.2. Mẫu đầu ra thực tế khi chạy 2 tiến trình song song (`shm_writer -b` ↔ `shm_reader -b`)

**Đầu ra của `shm_writer -b -p sample_demo -n 3`:**
```text
[Writer pid=1056] Created shared memory '/sample_demo_shm' (ring_cap=16, bidir=yes)
[Writer pid=1056] -> Sent seq=1 payload="Message #1 from writer pid=1056"
[Writer pid=1056] <- ACK seq=1 from reader pid=2360 | payload="ACK seq=1 (DATA)" | RTT=59675.82 us
[Writer pid=1056] -> Sent seq=2 payload="Message #2 from writer pid=1056"
[Writer pid=1056] <- ACK seq=2 from reader pid=2360 | payload="ACK seq=2 (DATA)" | RTT=777.70 us
[Writer pid=1056] -> Sent seq=3 payload="Message #3 from writer pid=1056"
[Writer pid=1056] <- ACK seq=3 from reader pid=2360 | payload="ACK seq=3 (DATA)" | RTT=651.71 us
[Writer pid=1056] -> Sent QUIT marker (seq=4)
[Writer pid=1056] <- ACK seq=4 from reader pid=2360 | payload="ACK seq=4 (QUIT)" | RTT=537.74 us
```

**Đầu ra của `shm_reader -b -p sample_demo -w 5000`:**
```text
[Reader pid=2360] Connected to '/sample_demo_shm' (creator_pid=1056, bidir=yes)
[Reader pid=2360] <- DATA seq=1 from pid=1056 (crc=0xcbef7c3a OK) | "Message #1 from writer pid=1056"
[Reader pid=2360] <- DATA seq=2 from pid=1056 (crc=0x6b871411 OK) | "Message #2 from writer pid=1056"
[Reader pid=2360] <- DATA seq=3 from pid=1056 (crc=0x20421172 OK) | "Message #3 from writer pid=1056"
[Reader pid=2360] <- QUIT seq=4 from pid=1056 (crc=0xcfb715ff OK) | "END_OF_STREAM"
[Reader pid=2360] Received QUIT marker. Total DATA messages: 3, CRC errors: 0
[Reader pid=2360] Cleaned up shared memory objects for 'sample_demo'.
```

---

## 5. Cách tự chạy lại kiểm thử

Trên máy ảo NetBSD:
```sh
cd ~/final_shm_ipc
make clean && make && make test
```
Hoặc để kiểm tra không còn sót đối tượng POSIX shared memory nào sau khi chạy test:
```sh
./shm_fork_demo -n 10
```
