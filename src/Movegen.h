#pragma once

// movegen.h
// Sinh nước đi cho struct board trong board.h.
//
//   generate_moves()    : nước đi GIẢ hợp lệ (pseudo-legal) vào mảng cố định, không cấp phát.
//                         Người gọi phải thử đi rồi kiểm tra vua có bị chiếu không
//                         (xem is_legal_after()).
//   generate_captures() : chỉ nước ăn quân / phong Hậu / bắt tốt qua đường (cho quiescence).
//   generate_legal_moves(): API cũ - trả về std::vector các nước hợp lệ hoàn toàn.

#include "board.h"

#include <vector>

struct move {
    signed char from;   // 0..63 (a1 = 0, h8 = 63), -1 nếu không có nước đi
    signed char to;
    char        promo;  // 'q','r','b','n' hoặc 0
};

inline move make_move(int from, int to, char promo = 0) {
    move m;
    m.from  = (signed char)from;
    m.to    = (signed char)to;
    m.promo = promo;
    return m;
}

inline bool operator==(const move& a, const move& b) {
    return a.from == b.from && a.to == b.to && a.promo == b.promo;
}
inline bool operator!=(const move& a, const move& b) { return !(a == b); }

const int MAX_MOVES = 256;

namespace movegen_detail {

typedef board::u64 u64;

const u64 FILE_A = 0x0101010101010101ULL;
const u64 FILE_H = 0x8080808080808080ULL;
const u64 RANK_1 = 0x00000000000000FFULL;
const u64 RANK_3 = 0x0000000000FF0000ULL;
const u64 RANK_6 = 0x0000FF0000000000ULL;
const u64 RANK_8 = 0xFF00000000000000ULL;

inline int pop_lsb(u64& x) {
    int s = attacks::lsb(x);
    x &= x - 1;
    return s;
}

inline void emit_pawn(move* mv, int& n, int from, int to, bool promo, bool all_promos) {
    if (!promo) { mv[n++] = make_move(from, to, 0); return; }
    mv[n++] = make_move(from, to, 'q');
    if (all_promos) {
        mv[n++] = make_move(from, to, 'r');
        mv[n++] = make_move(from, to, 'b');
        mv[n++] = make_move(from, to, 'n');
    }
}

// caps_only = true : chỉ ăn quân, phong Hậu và bắt tốt qua đường (quiescence).
inline int gen(const board& b, move* mv, bool caps_only) {
    using namespace attacks;
    int n = 0;

    const bool w     = b.white_to_move;
    const u64  own   = w ? b.white : b.black;
    const u64  enemy = w ? b.black : b.white;
    const u64  occ   = own | enemy;
    const u64  tmask = caps_only ? enemy : ~own;

    // ----- Mã -----
    for (u64 p = b.knight & own; p;) {
        int sq = pop_lsb(p);
        for (u64 t = T.knight[sq] & tmask; t;) mv[n++] = make_move(sq, pop_lsb(t));
    }
    // ----- Tượng -----
    for (u64 p = b.bishop & own; p;) {
        int sq = pop_lsb(p);
        for (u64 t = bishop_attacks(sq, occ) & tmask; t;) mv[n++] = make_move(sq, pop_lsb(t));
    }
    // ----- Xe -----
    for (u64 p = b.rook & own; p;) {
        int sq = pop_lsb(p);
        for (u64 t = rook_attacks(sq, occ) & tmask; t;) mv[n++] = make_move(sq, pop_lsb(t));
    }
    // ----- Hậu -----
    for (u64 p = b.queen & own; p;) {
        int sq = pop_lsb(p);
        for (u64 t = queen_attacks(sq, occ) & tmask; t;) mv[n++] = make_move(sq, pop_lsb(t));
    }
    // ----- Vua -----
    u64 kbb = b.king & own;
    if (kbb) {
        int ksq = lsb(kbb);
        for (u64 t = T.king[ksq] & tmask; t;) mv[n++] = make_move(ksq, pop_lsb(t));

        // Nhập thành: ô vua đi qua không được bị tấn công; ô đến kiểm tra sau khi đi.
        if (!caps_only) {
            int back = w ? 0 : 56;
            if (ksq == back + 4 && (b.castling & (w ? 3 : 12)) && !b.in_check(w)) {
                if ((b.castling & (w ? 1 : 4)) && board::has(b.rook & own, back + 7)
                    && !board::has(occ, back + 5) && !board::has(occ, back + 6)
                    && !b.square_attacked(back + 5, !w))
                    mv[n++] = make_move(ksq, back + 6);

                if ((b.castling & (w ? 2 : 8)) && board::has(b.rook & own, back)
                    && !board::has(occ, back + 1) && !board::has(occ, back + 2)
                    && !board::has(occ, back + 3)
                    && !b.square_attacked(back + 3, !w))
                    mv[n++] = make_move(ksq, back + 2);
            }
        }
    }

    // ----- Tốt (dùng phép dịch bit cho cả nhóm) -----
    {
        const u64 pawns = b.pawn & own;
        const u64 promo_rank = w ? RANK_8 : RANK_1;
        const int up = w ? 8 : -8;
        const bool all_promos = !caps_only;

        auto shift = [&](u64 x, int d) -> u64 { return d > 0 ? x << d : x >> (-d); };

        // Đi thẳng 1 ô
        u64 one = shift(pawns, up) & ~occ;
        // Đi thẳng 2 ô từ hàng xuất phát (chỉ khi ô giữa trống)
        u64 two = shift(one & (w ? RANK_3 : RANK_6), up) & ~occ;

        // Phong cấp bằng đi thẳng
        for (u64 t = one & promo_rank; t;) {
            int to = pop_lsb(t);
            emit_pawn(mv, n, to - up, to, true, all_promos);
        }
        if (!caps_only) {
            for (u64 t = one & ~promo_rank; t;) { int to = pop_lsb(t); mv[n++] = make_move(to - up, to); }
            for (u64 t = two; t;)               { int to = pop_lsb(t); mv[n++] = make_move(to - 2 * up, to); }
        }

        // Ăn chéo: trái (file giảm) và phải (file tăng)
        const int  dl = w ? 7 : -9;   // offset (to - from) của ăn chéo về phía file a
        const int  dr = w ? 9 : -7;   // offset của ăn chéo về phía file h
        u64 capl = shift(pawns & ~FILE_A, dl) & enemy;
        u64 capr = shift(pawns & ~FILE_H, dr) & enemy;
        for (u64 t = capl; t;) { int to = pop_lsb(t); emit_pawn(mv, n, to - dl, to, (promo_rank >> to) & 1, all_promos); }
        for (u64 t = capr; t;) { int to = pop_lsb(t); emit_pawn(mv, n, to - dr, to, (promo_rank >> to) & 1, all_promos); }

        // Bắt tốt qua đường
        if (b.ep_square >= 0 && !board::has(occ, b.ep_square)
            && board::has(enemy & b.pawn, b.ep_square - up)) {
            for (u64 t = T.pawn[w ? 1 : 0][b.ep_square] & pawns; t;)
                mv[n++] = make_move(pop_lsb(t), b.ep_square);
        }
    }

    return n;
}

}  // namespace movegen_detail

// Mọi nước đi giả hợp lệ của bên đang đi. Trả về số nước (<= MAX_MOVES).
inline int generate_moves(const board& b, move* mv) {
    return movegen_detail::gen(b, mv, false);
}

// Nước ăn quân, phong Hậu, bắt tốt qua đường.
inline int generate_captures(const board& b, move* mv) {
    return movegen_detail::gen(b, mv, true);
}

// Sau khi bên `mover_white` vừa đi, nước đó hợp lệ nếu vua của họ không bị chiếu.
inline bool is_legal_after(const board& after, bool mover_white) {
    return !after.in_check(mover_white);
}

// API cũ: tất cả nước đi hợp lệ của bên đang đi.
inline std::vector<move> generate_legal_moves(const board& b) {
    move mv[MAX_MOVES];
    int n = generate_moves(b, mv);
    const bool w = b.white_to_move;

    std::vector<move> out;
    out.reserve(n);
    for (int i = 0; i < n; i++) {
        board next = b;
        next.apply_move(mv[i].from, mv[i].to, mv[i].promo);
        if (is_legal_after(next, w)) out.push_back(mv[i]);
    }
    return out;
}

// Đếm số nút lá ở độ sâu depth. Dùng để kiểm tra bộ sinh nước đi.
inline unsigned long long perft(const board& b, int depth) {
    if (depth == 0) return 1;
    move mv[MAX_MOVES];
    int n = generate_moves(b, mv);
    const bool w = b.white_to_move;
    unsigned long long total = 0;
    for (int i = 0; i < n; i++) {
        board next = b;
        next.apply_move(mv[i].from, mv[i].to, mv[i].promo);
        if (!is_legal_after(next, w)) continue;
        total += (depth == 1) ? 1 : perft(next, depth - 1);
    }
    return total;
}
