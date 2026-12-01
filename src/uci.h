#pragma once

// uci.h
// Giao diện giao thức UCI (Universal Chess Interface).

// Chạy vòng lặp đọc lệnh UCI từ stdin, ghi phản hồi ra stdout.
// Trả về 0 khi nhận lệnh quit.
int run_uci_loop();
