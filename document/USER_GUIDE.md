# Hướng dẫn Biên dịch và Sử dụng (`USER_GUIDE.md`)

Tài liệu hướng dẫn chi tiết cách biên dịch, các tùy chọn dòng lệnh và các kịch bản thực hành minh họa giao tiếp giữa hai tiến trình qua Shared Memory trên **NetBSD 10.1**.

---

## 1. Biên dịch chương trình

Tại thư mục gốc dự án, chạy lệnh:

```sh
make clean
make
```

Sau khi biên dịch thành công (với `-Wall -Wextra -Werror -pedantic -std=c99`), hệ thống tạo ra 4 chương trình thực thi:
1. `./shm_writer` — Tiến trình A (tạo kênh Shared Memory, gửi thông điệp).
2. `./shm_reader` — Tiến trình B (mở kênh Shared Memory, nhận & xác thực CRC32, có thể phản hồi ACK).
3. `./shm_fork_demo` — Chương trình tự `fork()` tạo 2 tiến trình Cha–Con giao tiếp 2 chiều.
4. `./test_ipc` — Chương trình chạy 9 Unit Tests & Concurrency Stress Tests.

---

## 2. Tham số dòng lệnh chi tiết

### 2.1. `shm_writer` (Process A - Người gửi)

```text
Usage: ./shm_writer [options]
  -p <prefix>   Tên tiền tố kênh IPC (mặc định: ipc_demo)
  -m <text>     Gửi một thông điệp duy nhất rồi kết thúc
  -n <count>    Gửi <count> thông điệp đánh số tự động (mặc định: 5)
  -i            Chế độ tương tác nhập từ bàn phím (gõ 'quit' hoặc Ctrl+D để thoát)
  -b            Chế độ 2 chiều: chờ nhận ACK từ shm_reader và đo RTT
  -d <ms>       Độ trễ (ms) giữa mỗi lần gửi trong chế độ batch (mặc định: 0)
  -t <ms>       Thời gian chờ tối đa (ms) khi gửi/chờ ACK (-1 = vô hạn, mặc định: 10000)
  -U            Hủy liên kết (unlink) Shared Memory ngay khi kết thúc bình thường
  -h            Hiển thị trợ giúp
```

### 2.2. `shm_reader` (Process B - Người nhận)

```text
Usage: ./shm_reader [options]
  -p <prefix>   Tên tiền tố kênh IPC (mặc định: ipc_demo)
  -w <ms>       Chờ tối đa <ms> để shm_writer tạo kênh (mặc định: 5000)
  -t <ms>       Timeout chờ nhận thông điệp (-1 = vô hạn, mặc định: 10000)
  -n <max>      Dừng sau khi nhận đủ <max> thông điệp DATA (mặc định: 0 = tới khi gặp QUIT)
  -b            Chế độ 2 chiều: gửi lại thông điệp ACK cho shm_writer
  -k            Giữ lại Shared Memory (không tự unlink khi thoát)
  -q            Chế độ ít log (chỉ in tổng kết)
  -h            Hiển thị trợ giúp
```

### 2.3. `shm_fork_demo` (Minh họa Cha–Con bằng `fork`)

```text
Usage: ./shm_fork_demo [-n count] [-p prefix]
  -n <count>    Số lượng cặp thông điệp trao đổi (mặc định: 10)
  -p <prefix>   Tiền tố kênh IPC (mặc định: tự sinh theo PID)
  -h            Hiển thị trợ giúp
```

---

## 3. Các kịch bản thực hành minh họa

### Kịch bản A: Minh họa nhanh bằng `shm_fork_demo`
```sh
./shm_fork_demo -n 5
```
*Mô tả:* Tiến trình cha tạo vùng nhớ `/fork_demo_<pid>_shm`, `fork()` ra tiến trình con. Cha gửi 5 thông điệp, Con kiểm tra CRC32 và trả về 5 `ACK`, Cha đo RTT và in thống kê trung bình, cuối cùng dọn dẹp sạch vùng nhớ.

### Kịch bản B: Hai tiến trình độc lập chạy đồng thời (Bidirectional Request–ACK)
Mở 2 cửa sổ SSH/Terminal trên NetBSD:

- **Terminal 1 (Process B - Reader):**
  ```sh
  ./shm_reader -b -p lab_chan -w 15000
  ```
- **Terminal 2 (Process A - Writer):**
  ```sh
  ./shm_writer -b -p lab_chan -n 5 -d 300
  ```
*Kết quả:* Terminal 1 hiển thị từng thông điệp nhận được kèm mã CRC32 hợp lệ và gửi ACK về; Terminal 2 nhận được ACK kèm PID của Terminal 1 và thời gian RTT (microseconds).

### Kịch bản C: Chat tương tác giữa 2 tiến trình (`-i`)
- **Terminal 1:** `./shm_reader -b -w 30000`
- **Terminal 2:** `./shm_writer -b -i`

Gõ bất kỳ chuỗi nào ở Terminal 2 và nhấn Enter; Terminal 1 sẽ nhận ngay lập tức và trả ACK về cho Terminal 2. Gõ `quit` ở Terminal 2 để kết thúc cả hai tiến trình an toàn.

### Kịch bản D: Gửi tuần tự không cần chạy song song
```sh
./shm_writer -p batch_demo -m "Thong diep luu trong Shared Memory"
./shm_reader -p batch_demo
```
*Giải thích:* Nhờ cơ chế vùng nhớ dùng chung tồn tại trong kernel đến khi bị `shm_unlink`, `shm_reader` chạy sau vẫn đọc được dữ liệu do `shm_writer` để lại rồi tự dọn dẹp tài nguyên khi hoàn tất.
