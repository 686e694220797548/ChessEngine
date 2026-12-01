#pragma once

// minimax.h
// Giao diện tìm kiếm của engine.

#include "board.h"
#include "Movegen.h"  // struct move

#include <atomic>
#include <cstddef>
#include <functional>
#include <vector>

// Điểm chiếu hết (theo góc nhìn Trắng): +MATE_SCORE - ply nếu Trắng chiếu hết,
// -MATE_SCORE + ply nếu Đen chiếu hết. Có thể dùng để nhận biết điểm chiếu hết:
//     abs(score) > MATE_SCORE - 1000
const int MATE_SCORE = 100000;

// ---------------------------------------------------------------------
//  API cũ: minimax ở độ sâu cố định (đã giữ tương thích cho kiểm thử).
// ---------------------------------------------------------------------
// Tìm nước đi tốt nhất bằng minimax ở độ sâu cố định (tính theo nửa nước - ply).
//   b                : thế cờ hiện tại
//   depth            : độ sâu tìm kiếm (>= 1)
//   use_alpha_beta   : true = cắt tỉa alpha-beta (nhanh, cùng kết quả), false = minimax thuần
//   out_score        : (tùy chọn) nhận điểm của nước đi tốt nhất, theo góc nhìn TRẮNG
// Trả về nước đi tốt nhất, hoặc {-1, -1, 0} nếu không có nước đi hợp lệ.
move search_minimax(const board& b, int depth,
                    bool use_alpha_beta = true, int* out_score = nullptr);

// ---------------------------------------------------------------------
//  API mới: tìm kiếm lặp sâu (iterative deepening) + alpha-beta + PV
// ---------------------------------------------------------------------

// Giới hạn tìm kiếm gửi từ UCI (mọi đơn vị thời gian là mili-giây).
struct SearchLimits {
    int  max_depth   = 0;     // độ sâu tối đa (0 = không giới hạn theo độ sâu)
    int  movetime_ms  = 0;     // thời gian cứng cho một nước đi (0 = không dùng)
    long long max_nodes = 0;   // số nút tối đa (0 = không giới hạn)
    int  wtime = 0, btime = 0; // thời gian còn lại mỗi bên
    int  winc  = 0, binc  = 0; // bồi thường mỗi nước
    int  movestogo = 0;        // số nước còn lại trong kiểm định (0 = cả ván còn lại)
    bool infinite = false;      // chỉ dừng khi nhận lệnh stop

    // Khóa Zobrist của các thế đã xuất hiện TRƯỚC thế gốc trong ván (để phát hiện lặp thế).
    std::vector<unsigned long long> history;
};

// Thông tin một độ sâu hoàn tất, dùng cho dòng "info" của UCI.
struct SearchInfo {
    int  depth   = 0;
    int  score   = 0;          // điểm theo góc nhìn Trắng
    bool mate    = false;      // true = score là số nước chiếu hết
    long long nodes  = 0;
    long long time_ms = 0;
    int  hashfull = 0;         // phần nghìn bảng băm đã dùng
    std::vector<move> pv;
};

// Bảng chuyển vị (transposition table). Gọi khi nhận "setoption Hash" / "ucinewgame".
void tt_resize(size_t megabytes);   // đổi kích thước (đồng thời xóa)
void tt_clear();                    // xóa toàn bộ
int  tt_hashfull();                 // độ đầy theo phần nghìn (cho dòng info)

// Kết quả tìm kiếm cuối cùng.
struct SearchResult {
    move best{-1, -1, 0};
    int  score = 0;
    bool mate  = false;
    int  depth = 0;
    long long nodes = 0;
    std::vector<move> pv;
};

// Tìm kiếm ở thế b.
//   stop    : cờ dừng do luồng UCI đặt (lệnh stop / quit).
//   on_info : gọi sau mỗi độ sâu hoàn tất (để in dòng info).
// Trả về nước đi tốt nhất của độ sâu hoàn tất gần nhất; {-1,-1,0} nếu hết nước.
SearchResult search(const board& b, const SearchLimits& lim,
                    std::atomic<bool>& stop,
                    const std::function<void(const SearchInfo&)>& on_info);
