# sbpipe — Synchronized Pipe Character Device Driver

`sbpipe` là một Linux kernel module (character device driver) được phát triển từ driver cơ bản `simplebuf.c` trong khuôn khổ bài tập lớn môn Lập trình điều khiển thiết bị (HKI, 2026–2027). Module đăng ký hai thiết bị ký tự độc lập là `/dev/sbpipe0` và `/dev/sbpipel` (major cấp động, minor `0` và `1`).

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
