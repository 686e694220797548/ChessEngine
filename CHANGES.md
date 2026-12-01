# Tối ưu MyChessEngine

Đo bằng lệnh `bench`:  echo "bench 12" | ./chess_engine
(Số nút là tất định: dùng để kiểm tra mọi thay đổi có làm đổi hành vi search không.)

## File mới / đổi
- src/tables.h   (mới)  bảng tấn công, magic bitboard, khóa Zobrist
- src/board.h           mailbox + khóa băm tăng dần, apply_move nhanh, apply_null, attackers_to
- src/Movegen.h         sinh nước đi vào mảng cố định (không std::vector); API cũ vẫn giữ
- src/Minimax.cpp       search mới: negamax + PVS + TT + null-move + LMR + futility/LMP/RFP
                        + SEE + quiescence + phát hiện lặp thế / luật 50 nước. API cũ vẫn giữ
- src/minimax.h         SearchLimits::history, tt_resize/tt_clear/tt_hashfull
- src/uci.cpp           option Hash (mặc định 64MB), ucinewgame xóa TT, lệnh bench, info nps/hashfull
- src/eval.cpp          chỉ thay lsb bằng lệnh CPU (trọng số giữ nguyên)

## Lưu ý tương thích
- struct move: from/to giờ là signed char (trước là int).
- Hash mặc định 64MB (trước đây option có nhưng bị bỏ qua).
