# Kiến trúc sbpipe

- Hai thiết bị ký tự: `/dev/sbpipe0` (minor 0) và `/dev/sbpipel` (minor 1), major động.
- Ring buffer riêng theo từng minor, `capacity` mặc định 4096 byte.
- Đồng bộ bằng `spin_lock_irqsave` / `spin_unlock_irqrestore` và wait queue riêng cho đọc/ghi.
- Hỗ trợ `O_NONBLOCK`, `poll()`, ngắt tín hiệu (`ERESTARTSYS`/`EINTR`), `noop_llseek` (`-ESPIPE`).
