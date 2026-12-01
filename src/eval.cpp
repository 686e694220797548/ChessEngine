// eval.cpp
//
// Hàm đánh giá đầy đủ (hand-crafted evaluation), đơn vị centipawn.
// Gồm: vật chất, piece-square table, tapered eval (middlegame <-> endgame),
//      cặp tượng, cấu trúc tốt (chồng/cô lập/thông), xe trên cột mở,
//      độ cơ động, lá chắn tốt trước vua, tempo.

#include "board.h"
#include "eval.h"

namespace {

typedef board::u64 u64;

// ---------------------------------------------------------------------
//  Bảng điểm theo ô (viết từ góc nhìn Trắng, hàng 8 ở trên cùng).
//  Với Trắng: index = sq ^ 56. Với Đen: index = sq (lật dọc).
// ---------------------------------------------------------------------
const int PST_PAWN[64] = {
      0,  0,  0,  0,  0,  0,  0,  0,
     50, 50, 50, 50, 50, 50, 50, 50,
     10, 10, 20, 30, 30, 20, 10, 10,
      5,  5, 10, 25, 25, 10,  5,  5,
      0,  0,  0, 20, 20,  0,  0,  0,
      5, -5,-10,  0,  0,-10, -5,  5,
      5, 10, 10,-20,-20, 10, 10,  5,
      0,  0,  0,  0,  0,  0,  0,  0
};
const int PST_KNIGHT[64] = {
    -50,-40,-30,-30,-30,-30,-40,-50,
    -40,-20,  0,  0,  0,  0,-20,-40,
    -30,  0, 10, 15, 15, 10,  0,-30,
    -30,  5, 15, 20, 20, 15,  5,-30,
    -30,  0, 15, 20, 20, 15,  0,-30,
    -30,  5, 10, 15, 15, 10,  5,-30,
    -40,-20,  0,  5,  5,  0,-20,-40,
    -50,-40,-30,-30,-30,-30,-40,-50
};
const int PST_BISHOP[64] = {
    -20,-10,-10,-10,-10,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5, 10, 10,  5,  0,-10,
    -10,  5,  5, 10, 10,  5,  5,-10,
    -10,  0, 10, 10, 10, 10,  0,-10,
    -10, 10, 10, 10, 10, 10, 10,-10,
    -10,  5,  0,  0,  0,  0,  5,-10,
    -20,-10,-10,-10,-10,-10,-10,-20
};
const int PST_ROOK[64] = {
      0,  0,  0,  0,  0,  0,  0,  0,
      5, 10, 10, 10, 10, 10, 10,  5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
      0,  0,  0,  5,  5,  0,  0,  0
};
const int PST_QUEEN[64] = {
    -20,-10,-10, -5, -5,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5,  5,  5,  5,  0,-10,
     -5,  0,  5,  5,  5,  5,  0, -5,
      0,  0,  5,  5,  5,  5,  0, -5,
    -10,  5,  5,  5,  5,  5,  0,-10,
    -10,  0,  5,  0,  0,  0,  0,-10,
    -20,-10,-10, -5, -5,-10,-10,-20
};
const int PST_KING_MG[64] = {
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -20,-30,-30,-40,-40,-30,-30,-20,
    -10,-20,-20,-20,-20,-20,-20,-10,
     20, 20,  0,  0,  0,  0, 20, 20,
     20, 30, 10,  0,  0, 10, 30, 20
};
const int PST_KING_EG[64] = {
    -50,-40,-30,-20,-20,-30,-40,-50,
    -30,-20,-10,  0,  0,-10,-20,-30,
    -30,-10, 20, 30, 30, 20,-10,-30,
    -30,-10, 30, 40, 40, 30,-10,-30,
    -30,-10, 30, 40, 40, 30,-10,-30,
    -30,-10, 20, 30, 30, 20,-10,-30,
    -30,-30,  0,  0,  0,  0,-30,-30,
    -50,-30,-30,-30,-30,-30,-30,-50
};

// ---------------------------------------------------------------------
//  Hằng số
// ---------------------------------------------------------------------
const int VAL_PAWN   = 100;
const int VAL_KNIGHT = 320;
const int VAL_BISHOP = 330;
const int VAL_ROOK   = 500;
const int VAL_QUEEN  = 900;

const int BISHOP_PAIR_MG = 30, BISHOP_PAIR_EG = 50;

const int DOUBLED_MG  = -10, DOUBLED_EG  = -15;
const int ISOLATED_MG = -12, ISOLATED_EG = -18;
// Thưởng tốt thông theo hàng (tính từ phía bên đó)
const int PASSED_MG[8] = { 0,  5, 10, 20,  35,  60, 100, 0 };
const int PASSED_EG[8] = { 0, 10, 20, 40,  70, 120, 200, 0 };

const int ROOK_OPEN_FILE      = 20;
const int ROOK_SEMIOPEN_FILE  = 10;

const int MOB_KNIGHT = 4, MOB_BISHOP = 4, MOB_ROOK = 2, MOB_QUEEN = 1;

const int KING_SHIELD_MG = 10;   // mỗi tốt che trước vua
const int TEMPO          = 10;

const int MAX_PHASE = 24;        // 4*N/B(1) + 4*R(2) + 2*Q(4) = 24

struct Score { int mg; int eg; };

// ---------------------------------------------------------------------
//  Hàm hỗ trợ
// ---------------------------------------------------------------------
inline int lsb(u64 x) { return board::lsb(x); }

inline u64 file_mask(int f) { return 0x0101010101010101ULL << f; }
inline u64 rank_mask(int r) { return 0xFFULL << (8 * r); }

inline u64 adjacent_files(int f) {
    u64 m = 0;
    if (f > 0) m |= file_mask(f - 1);
    if (f < 7) m |= file_mask(f + 1);
    return m;
}

// Các ô nằm "phía trước" hàng r theo hướng đi của bên đó
inline u64 ahead_mask(int r, bool white) {
    if (white) return (r >= 7) ? 0ULL : (~0ULL << (8 * (r + 1)));
    return (1ULL << (8 * r)) - 1ULL;  // r = 0 -> 0
}

// ---------------------------------------------------------------------
//  Đánh giá riêng cho một bên (trả về mg/eg từ góc nhìn bên đó)
// ---------------------------------------------------------------------
Score eval_side(const board& b, bool white) {
    const u64 own     = white ? b.white : b.black;
    const u64 enemy   = white ? b.black : b.white;
    const u64 occ     = b.white | b.black;
    const u64 my_pawn = b.pawn & own;
    const u64 en_pawn = b.pawn & enemy;

    Score s = {0, 0};
    u64 bb;

    // ----- Tốt -----
    bb = my_pawn;
    while (bb) {
        int sq = lsb(bb);
        bb &= bb - 1;
        int f = sq % 8, r = sq / 8;
        int idx = white ? (sq ^ 56) : sq;
        int rel_rank = white ? r : 7 - r;

        s.mg += VAL_PAWN + PST_PAWN[idx];
        s.eg += VAL_PAWN + PST_PAWN[idx];

        // Tốt chồng
        if (board::popcount(my_pawn & file_mask(f)) > 1) {
            s.mg += DOUBLED_MG;
            s.eg += DOUBLED_EG;
        }
        // Tốt cô lập
        if (!(my_pawn & adjacent_files(f))) {
            s.mg += ISOLATED_MG;
            s.eg += ISOLATED_EG;
        }
        // Tốt thông
        u64 front = (file_mask(f) | adjacent_files(f)) & ahead_mask(r, white);
        if (!(en_pawn & front)) {
            s.mg += PASSED_MG[rel_rank];
            s.eg += PASSED_EG[rel_rank];
        }
    }

    // ----- Mã -----
    bb = b.knight & own;
    while (bb) {
        int sq = lsb(bb);
        bb &= bb - 1;
        int idx = white ? (sq ^ 56) : sq;
        int mob = board::popcount(board::knight_attacks(sq) & ~own) * MOB_KNIGHT;
        s.mg += VAL_KNIGHT + PST_KNIGHT[idx] + mob;
        s.eg += VAL_KNIGHT + PST_KNIGHT[idx] + mob;
    }

    // ----- Tượng -----
    bb = b.bishop & own;
    if (board::popcount(bb) >= 2) {
        s.mg += BISHOP_PAIR_MG;
        s.eg += BISHOP_PAIR_EG;
    }
    while (bb) {
        int sq = lsb(bb);
        bb &= bb - 1;
        int idx = white ? (sq ^ 56) : sq;
        int mob = board::popcount(board::slide_attacks(sq, occ, true, false) & ~own) * MOB_BISHOP;
        s.mg += VAL_BISHOP + PST_BISHOP[idx] + mob;
        s.eg += VAL_BISHOP + PST_BISHOP[idx] + mob;
    }

    // ----- Xe -----
    bb = b.rook & own;
    while (bb) {
        int sq = lsb(bb);
        bb &= bb - 1;
        int f = sq % 8;
        int idx = white ? (sq ^ 56) : sq;
        int mob = board::popcount(board::slide_attacks(sq, occ, false, true) & ~own) * MOB_ROOK;
        int open = 0;
        if (!(my_pawn & file_mask(f))) {
            open = (en_pawn & file_mask(f)) ? ROOK_SEMIOPEN_FILE : ROOK_OPEN_FILE;
        }
        s.mg += VAL_ROOK + PST_ROOK[idx] + mob + open;
        s.eg += VAL_ROOK + PST_ROOK[idx] + mob + open;
    }

    // ----- Hậu -----
    bb = b.queen & own;
    while (bb) {
        int sq = lsb(bb);
        bb &= bb - 1;
        int idx = white ? (sq ^ 56) : sq;
        int mob = board::popcount(board::slide_attacks(sq, occ, true, true) & ~own) * MOB_QUEEN;
        s.mg += VAL_QUEEN + PST_QUEEN[idx] + mob;
        s.eg += VAL_QUEEN + PST_QUEEN[idx] + mob;
    }

    // ----- Vua -----
    bb = b.king & own;
    if (bb) {
        int sq = lsb(bb);
        int f = sq % 8, r = sq / 8;
        int idx = white ? (sq ^ 56) : sq;
        s.mg += PST_KING_MG[idx];
        s.eg += PST_KING_EG[idx];

        // Lá chắn tốt: 2 hàng phía trước vua, trên 3 cột f-1..f+1
        int dir = white ? 1 : -1;
        u64 zone = 0;
        for (int d = 1; d <= 2; d++) {
            int rr = r + dir * d;
            if (rr >= 0 && rr < 8) zone |= rank_mask(rr);
        }
        zone &= file_mask(f) | adjacent_files(f);
        s.mg += board::popcount(my_pawn & zone) * KING_SHIELD_MG;
    }

    return s;
}

}  // namespace

// Điểm theo góc nhìn của BÊN ĐANG ĐI (dương = bên đang đi đang hơn), đơn vị centipawn.
int evaluate(const board& b) {
    // Thiếu lực lượng chiếu hết: K vs K, K+Mã/Tượng vs K
    if (!b.pawn && !b.rook && !b.queen && board::popcount(b.knight | b.bishop) <= 1)
        return 0;

    Score w = eval_side(b, true);
    Score k = eval_side(b, false);
    int mg = w.mg - k.mg;
    int eg = w.eg - k.eg;

    // Giai đoạn ván cờ: 24 = khai cuộc/trung cuộc đầy đủ quân, 0 = tàn cuộc thuần
    int phase = board::popcount(b.knight | b.bishop)
              + 2 * board::popcount(b.rook)
              + 4 * board::popcount(b.queen);
    if (phase > MAX_PHASE) phase = MAX_PHASE;

    int score = (mg * phase + eg * (MAX_PHASE - phase)) / MAX_PHASE;  // góc nhìn Trắng
    score += b.white_to_move ? TEMPO : -TEMPO;

    return b.white_to_move ? score : -score;
}

// Giá trị vật chất dùng chung cho việc sắp xếp nước đi (MVV-LVA).
int piece_value(char t) {
    switch (t) {
        case 'p': return VAL_PAWN;
        case 'n': return VAL_KNIGHT;
        case 'b': return VAL_BISHOP;
        case 'r': return VAL_ROOK;
        case 'q': return VAL_QUEEN;
        default:  return 0;
    }
}