# sbpipe — Synchronized Pipe Character Device Driver

Bài tập lớn môn Lập trình điều khiển thiết bị (HK I, 2026–2027), phát triển từ `simplebuf.c` thành hai character device `/dev/sbpipe0` và `/dev/sbpipel`.

## Môi trường kiểm thử
- Nền tảng: Máy ảo Ubuntu (x86-64), VirtualBox
- Kernel: `7.0.0-48-generic`, 3 CPU
- Tham số module: `capacity` (mặc định `4096`)

## Biên dịch và nạp/gỡ
```bash
make clean && make
sudo insmod src/sbpipe.ko
ls -l /dev/sbpipe0 /dev/sbpipel
sudo rmmod sbpipe
```

## Chạy kiểm thử tự động
```bash
sudo ./tests/run_tests.sh 60
```

## Kiểm chứng bản lỗi cố ý
```bash
sudo ./tests/bin/sbpipe_test 10 | tee logs/buggy_run.log
```
