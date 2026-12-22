# sbpipe — Synchronized Pipe Character Device Driver

`sbpipe` là một Linux kernel module (character device driver) được phát triển từ driver cơ bản `simplebuf.c` trong khuôn khổ bài tập lớn môn **Lập trình điều khiển thiết bị** (HK I, 2026–2027). Module đăng ký hai thiết bị ký tự độc lập là `/dev/sbpipe0` và `/dev/sbpipel` (major cấp động, minor `0` và `1`).

Mỗi thiết bị hoạt động như một pipe có bộ đệm vòng (ring buffer) riêng: cho phép nhiều tiến trình/luồng ghi và đọc đồng thời một cách an toàn, đảm bảo **không mất dữ liệu, không đọc trùng, và không trộn lẫn (interleaving)** dữ liệu giữa các tiến trình ghi. Khác với `simplebuf.c` chỉ phục vụ lưu trữ/đọc-ghi đơn giản trên một vùng nhớ tĩnh, `sbpipe` bổ sung quản lý số lượng người đọc/ghi đang mở (`readers`/`writers`), cơ chế ngủ/đánh thức theo điều kiện (wait queue), xử lý `O_NONBLOCK`, ngắt tín hiệu, kiểm tra con trỏ người dùng an toàn và kiểm thử tải nhiều luồng (`4W+4R`).

Repo này bao gồm:
- Mã nguồn kernel module chuẩn (`src/sbpipe.c` và bản đồng bộ `driver/sbpipe.c`).
- Bộ kiểm thử tự động viết bằng C và shell script (`tests/`).
- Các script tiện ích nạp, gỡ và kiểm tra log kernel (`scripts/`).
- Toàn bộ log kiểm thử chuẩn 60 giây (`logs/last_run.log`, `logs/last_dmesg.log`) và log đối chứng bản lỗi cố ý (`logs/buggy_run.log`).
- Tài liệu mô tả kiến trúc và dàn ý báo cáo (`docs/`).

---

## 1. Tổng quan chức năng driver

- **Hai thiết bị độc lập:** Tự động tạo `/dev/sbpipe0` (minor `0`) và `/dev/sbpipel` (minor `1`) khi nạp module bằng cơ chế cấp phát số major động. Mỗi thiết bị sở hữu một ring buffer, cơ chế khóa bảo vệ và hàng đợi chờ (wait queue) riêng biệt, không dùng chung trạng thái; dữ liệu ghi vào `/dev/sbpipe0` hoàn toàn tách biệt với `/dev/sbpipel`.
- **Tham số module:** `capacity` — dung lượng bộ đệm vòng tính bằng byte (mặc định: `4096` byte). Có thể truyền khi `insmod` để kiểm thử các cấu hình bộ đệm khác nhau (ví dụ `capacity=512` hoặc `capacity=4096`).
- **Quản lý tham chiếu & vòng đời FD:** Đếm số luồng/tiến trình mở ở chế độ đọc (`readers`) và ghi (`writers`) thông qua `open()` / `release()`, giúp phân biệt trạng thái "đang chờ writer ghi tiếp" với "EOF thật sự" khi bộ đệm rỗng.
- **Bảng đặc tả hành vi của driver:**

| Tình huống | Kết quả / Hành vi |
| :--- | :--- |
| `read()` khi bộ đệm có dữ liệu | Trả tối đa số byte yêu cầu theo thứ tự FIFO (byte cũ nhất trước) và giải phóng chỗ đã đọc |
| `read()` khi rỗng, còn tiến trình ghi đang mở | Đưa tiến trình vào trạng thái ngủ (blocking) chờ đến khi có dữ liệu |
| `read()` khi rỗng, không còn tiến trình ghi nào mở | Trả về `0` (EOF) |
| `write()` khi bộ đệm còn chỗ | Lưu nhiều byte nhất có thể và trả về số byte thực tế đã ghi |
| `write()` khi bộ đệm đầy | Đưa tiến trình vào trạng thái ngủ (blocking) chờ đến khi có chỗ trống |
| `write()` với kích thước $\le 64$ byte | Lưu trọn vẹn trong một lần ghi, không bị xen kẽ bởi tiến trình ghi khác |
| Mở thiết bị với cờ `O_NONBLOCK` khi lẽ ra phải ngủ | Trả ngay về `-EAGAIN` |
| Nhận tín hiệu (signal) khi đang ngủ trong `read()`/`write()` | Thoát khỏi hàng đợi chờ và trả về `-ERESTARTSYS` (`EINTR` ở user-space) |
| Con trỏ người dùng (user pointer) không hợp lệ | Trả về `-EFAULT`, dữ liệu và chỉ số bộ đệm không bị thay đổi |
| `poll()` | Báo `POLLIN` khi có dữ liệu để đọc, `POLLOUT` khi còn chỗ trống để ghi |
| `lseek()` | Trả về `-1` với lỗi `ESPIPE` (thiết bị là luồng tuần tự, không hỗ trợ tua) |
| `rmmod` khi vẫn còn file descriptor đang mở | Bị từ chối (`Device or resource busy`); sau khi đóng hết FD sẽ gỡ sạch module |

---

## 2. Cấu trúc thư mục

```text
sbpipe/
├── docs/
│   ├── architecture.md              # Mô tả ngắn kiến trúc thiết bị & đồng bộ hóa
│   └── report_outline_7_sections.md # Dàn ý 7 mục cho báo cáo BTL
├── driver/
│   └── sbpipe.c                     # Bản đồng bộ từ src/sbpipe.c cho bố cục nộp bài
├── src/
│   └── sbpipe.c                     # Mã nguồn kernel module chính (Kbuild hiện tại)
├── tests/
│   ├── run_tests.sh                 # Script chạy toàn bộ test & xuất log chuẩn
│   └── sbpipe_test.c                # Chương trình kiểm thử C (TC01–TC09, stress 4W+4R)
├── scripts/
│   ├── load_sbpipe.sh               # Nạp module & kiểm tra /dev, /proc/devices, /sys/class
│   ├── unload_sbpipe.sh             # Gỡ module sbpipe
│   └── check_dmesg.sh               # Lọc nhanh cảnh báo kernel (Oops/BUG/WARNING/Call trace)
├── logs/
│   ├── last_run.log                 # Log stress test 60s chuẩn (EXIT=0, 14 passed, 0 failed)
│   ├── last_dmesg.log               # Log dmesg sạch tương ứng lần chạy 60s
│   └── buggy_run.log                # Log đối chứng bản lỗi cố ý sbpipe_buggy.ko (BUGGY_EXIT=1)
├── Makefile                         # Makefile biên dịch module và bộ test
├── run_tests.sh                     # Wrapper ở thư mục gốc gọi ./tests/run_tests.sh
├── .gitignore
├── .gitattributes
└── README.md
```

---

## 3. Môi trường kiểm thử và yêu cầu

- **Hệ điều hành guest:** Máy ảo Ubuntu (`sbpipe-vm`, x86-64) chạy trên VirtualBox, truy cập qua SSH (`ssh -p 2223 nguyenquang@localhost` từ host Windows).
- **Kernel & CPU:** Linux `7.0.0-48-generic`, `3 vCPU` (nên dùng tối thiểu 2 vCPU trở lên để tranh chấp đa luồng và race condition có cơ hội xuất hiện rõ rệt).
- **Công cụ bắt buộc:** `build-essential`, `gcc`, `make`, `git`, cùng `linux-headers-$(uname -r)` khớp chính xác với `vermagic` của kernel đang chạy.
- **Lưu ý vận hành:** Tránh dán khối lệnh dài có `sudo` ngay lúc chưa xác thực mật khẩu (`sudo -v` trước); luôn dọn các file/thư mục build tạm sau khi thử nghiệm bản lỗi.

---

## 4. Kiến trúc đồng bộ hóa & bất biến thiết kế

- **Cô lập theo minor:** Mỗi `struct sbpipe_dev` (minor `0` và `1`) giữ riêng `buf`, `capacity`, `head`, `tail`, `count`, `readers`, `writers`, khóa bảo vệ và hàng đợi chờ.
- **Vùng tới hạn & wait queue:** Bảo vệ thao tác đọc/ghi ring buffer bằng `spin_lock_irqsave` / `spin_unlock_irqrestore` kết hợp wait queue riêng cho chiều đọc/ghi; khi tỉnh dậy sau `wait_event_*`, điều kiện luôn được kiểm tra lại để chống *spurious wakeup*.
- **Nguyên tắc an toàn lỗi (`EFAULT` & `ESPIPE`):** Dữ liệu từ user-space được kiểm tra/sao chép trước khi commit chỉ số vòng; nếu `copy_from_user`/`copy_to_user` lỗi thì trả `-EFAULT` mà không làm lệch `head`/`tail`/`count`. `lseek` bị vô hiệu hóa (`-ESPIPE`) vì thiết bị là luồng tuần tự.
- **Ghi chú mở rộng tham chiếu:** Khi chuyển sang môi trường bật `lockdep` hoặc kernel mới hơn, cần rà soát kỹ ngữ cảnh ngủ/ngắt (tránh giữ spinlock qua vùng có thể ngủ) và cập nhật hook `llseek` theo chuẩn kernel tương ứng.

---

## 5. Biên dịch, nạp và gỡ module

```bash
cd ~/sbpipe
make clean && make
./scripts/load_sbpipe.sh 4096
ls -l /dev/sbpipe0 /dev/sbpipel
cat /sys/module/sbpipe/parameters/capacity 2>/dev/null || true
./scripts/check_dmesg.sh
./scripts/unload_sbpipe.sh
```

Khi gỡ module bằng `sudo rmmod sbpipe`, nếu còn tiến trình đang giữ file descriptor mở tới `/dev/sbpipe0` hoặc `/dev/sbpipel`, kernel sẽ từ chối gỡ để tránh dangling pointer.

---

## 6. Kiểm thử tự động và đối chứng lỗi đồng thời

### 6.1 Chạy bộ kiểm thử chuẩn (`sbpipe.ko`, 60 giây `4W+4R`)

```bash
cd ~/sbpipe
sudo rmmod sbpipe 2>/dev/null || true
sudo ./run_tests.sh 60
echo "EXIT=$?"
tail -n 30 logs/last_run.log
```

Kết quả chuẩn đã lưu tại `logs/last_run.log` và `logs/last_dmesg.log`:
- Tổng kết: **`14 passed, 0 failed`**, **`EXIT=0`**.
- Stress test `4W+4R` (60s): `written=4630329 packets`, `read=4630329 packets`, `bad=0`.
- `dmesg`: sạch, không ghi nhận `Oops`, `BUG:`, `WARNING:` hay `Call trace`.

### 6.2 Kiểm chứng bản lỗi cố ý (`sbpipe_buggy.ko`)

Để chứng minh bộ test phát hiện được race condition khi bỏ khóa đồng bộ, build bản lỗi trong thư mục tạm `/tmp/sbpipe_buggy_build`, chạy 10s lưu `logs/buggy_run.log`, sau đó gỡ bản lỗi và khôi phục `sbpipe.ko`:

```bash
cd ~/sbpipe
rm -rf /tmp/sbpipe_buggy_build && mkdir -p /tmp/sbpipe_buggy_build
cp src/sbpipe_buggy.c /tmp/sbpipe_buggy_build/sbpipe_buggy.c
cat <<'EOF' > /tmp/sbpipe_buggy_build/Kbuild
obj-m := sbpipe_buggy.o
ccflags-y := -Wall -Wextra
EOF

make -C /lib/modules/$(uname -r)/build M=/tmp/sbpipe_buggy_build CC=x86_64-linux-gnu-gcc modules
sudo rmmod sbpipe 2>/dev/null || true
sudo insmod /tmp/sbpipe_buggy_build/sbpipe_buggy.ko
ls -l /dev/sbpipe0 /dev/sbpipel

set +e
sudo ./tests/bin/sbpipe_test 10 | tee logs/buggy_run.log
echo "BUGGY_EXIT=${PIPESTATUS[0]}"
set -e

sudo rmmod sbpipe_buggy || true
rm -rf /tmp/sbpipe_buggy_build
make -C /lib/modules/$(uname -r)/build M=$PWD CC=x86_64-linux-gnu-gcc modules
sudo insmod src/sbpipe.ko
lsmod | grep sbpipe
```

Kết quả đối chứng đã ghi nhận:
- Các test đơn luồng (`TC01`–`TC08`) vẫn pass.
- `TC09` (`4W+4R`, 10s) fail rõ rệt: `WARN: reader 3 timed out, cancelling`, `written=44925513 packets`, `read=471714 packets`, `bad=31306741`, `SUMMARY: 13 passed, 1 failed`, `BUGGY_EXIT=1`.

### 6.3 Bảng so sánh đối chứng

| Tiêu chí | Bản chuẩn (`sbpipe.ko`) | Bản lỗi cố ý (`sbpipe_buggy.ko`) |
| :--- | :--- | :--- |
| Đồng bộ hóa | Có khóa bảo vệ + wait queue | Bỏ khóa ở các thao tác chính |
| Kết quả | `14 passed, 0 failed` (`EXIT=0`) | `13 passed, 1 failed` (`BUGGY_EXIT=1`) |
| Gói ghi / đọc (`TC09`) | `4630329` / `4630329` | `44925513` / `471714` |
| Gói lỗi (`bad`) | `0` | `31306741` |
| Cảnh báo / treo luồng | Không có | `WARN: reader 3 timed out, cancelling` (`EINTR`) |
| Trạng thái `dmesg` | Sạch (`logs/last_dmesg.log`) | Mất/lệch/trộn dữ liệu do race condition |

---

## 7. Thu thập log, xử lý sự cố và chuẩn bị báo cáo PDF

Chạy trên PowerShell máy host Windows (ngoài phiên SSH) để tải log làm Phụ lục báo cáo:

```powershell
mkdir C:\Users\Public\sbpipe_submission -Force
scp -P 2223 nguyenquang@localhost:~/sbpipe/logs/last_run.log C:\Users\Public\sbpipe_submission\
scp -P 2223 nguyenquang@localhost:~/sbpipe/logs/last_dmesg.log C:\Users\Public\sbpipe_submission\
scp -P 2223 nguyenquang@localhost:~/sbpipe/logs/buggy_run.log C:\Users\Public\sbpipe_submission\
scp -P 2223 nguyenquang@localhost:~/sbpipe/README.md C:\Users\Public\sbpipe_submission\
```

- **Quy cách báo cáo:** Tối đa `10` trang nội dung chính (chưa tính Phụ lục), cỡ chữ `12pt`, mã nguồn/log dùng font monospace; Phụ lục giữ nguyên toàn văn `logs/last_run.log` và `logs/last_dmesg.log` của lần chạy 60s cuối.
- **Sự cố thường gặp:**
  - `insmod: ERROR: could not load module ...: No such file or directory`: chưa build `.ko` hoặc sai đường dẫn; kiểm tra `ls -la` trước khi nạp.
  - `The token '&&' is not a valid statement separator`: đang dán lệnh Linux vào PowerShell thay vì phiên SSH vào VM.
  - Kẹt dấu `>` / `<` khi dùng heredoc: bấm `Ctrl+C` hủy ghi dở, sau đó sửa trực tiếp `README.md` trên GitHub hoặc ghi lại bằng `cat <<'EOF' > README.md` có dòng `EOF` đóng riêng.
  - `bad interpreter` / `^M`: file shell bị CRLF; chạy `dos2unix run_tests.sh tests/run_tests.sh scripts/*.sh`.
