#pragma once

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

#include "tables.h"

// Quy ước ô cờ: a1 = bit 0, b1 = bit 1, ..., h1 = bit 7, a2 = bit 8, ..., h8 = bit 63
struct board {
    typedef unsigned long long u64;

    // Bitboard theo loại quân (cũng truy cập được qua pcs[0..5] = p,n,b,r,q,k)
    union {
        struct { u64 pawn, knight, bishop, rook, queen, king; };
        u64 pcs[6];
    };

    // Bitboard theo màu
    u64 white;
    u64 black;

    // Trạng thái ván cờ
    bool white_to_move;
    int  castling;   // bit0 = K, bit1 = Q, bit2 = k, bit3 = q
    int  ep_square;  // ô bắt tốt qua đường, -1 nếu không có
    int  halfmove;
    int  fullmove;

    // Mailbox: mb[sq] = 0 (trống) hoặc 1..6 = tốt, mã, tượng, xe, hậu, vua
    signed char mb[64];
    // Khóa Zobrist của thế cờ (cập nhật tăng dần trong apply_move)
    u64 key;

    enum { NONE = 0, PAWN = 1, KNIGHT = 2, BISHOP = 3, ROOK = 4, QUEEN = 5, KING = 6 };

    static int piece_index(char t) {
        switch (t) {
            case 'p': return PAWN;
            case 'n': return KNIGHT;
            case 'b': return BISHOP;
            case 'r': return ROOK;
            case 'q': return QUEEN;
            case 'k': return KING;
            default:  return NONE;
        }
    }

    void reset() {
        pawn = knight = bishop = rook = queen = king = 0;
        white = black = 0;
        std::memset(mb, 0, sizeof(mb));
        key           = 0;
        white_to_move = true;
        castling      = 0;
        ep_square     = -1;
        halfmove      = 0;
        fullmove      = 1;
    }

    // ------------------------------------------------------------------
    //  FEN
    // ------------------------------------------------------------------
    // Trả về false (và giữ nguyên bàn cờ) nếu FEN không hợp lệ.
    bool fen_setposition(const std::string& fen =
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") {
        std::istringstream in(fen);
        std::string placement, side, castle, ep;
        if (!(in >> placement >> side)) return false;
        if (!(in >> castle)) castle = "-";
        if (!(in >> ep)) ep = "-";

        board b;
        b.reset();

        // 1) Vị trí quân
        int file = 0, rank = 7;
        for (size_t i = 0; i < placement.size(); i++) {
            char c = placement[i];
            if (c == '/') {
                if (file != 8 || rank == 0) return false;
                rank--;
                file = 0;
            } else if (c >= '1' && c <= '8') {
                file += c - '0';
                if (file > 8) return false;
            } else {
                char t = (char)std::tolower((unsigned char)c);
                if (!b.bb_of(t) || file > 7) return false;
                b.put(rank * 8 + file, t, std::isupper((unsigned char)c) != 0);
                file++;
            }
        }
        if (rank != 0 || file != 8) return false;

        // 2) Bên đi
        if (side == "w")      b.white_to_move = true;
        else if (side == "b") b.white_to_move = false;
        else return false;

        // 3) Quyền nhập thành
        if (castle != "-") {
            for (size_t i = 0; i < castle.size(); i++) {
                switch (castle[i]) {
                    case 'K': b.castling |= 1; break;
                    case 'Q': b.castling |= 2; break;
                    case 'k': b.castling |= 4; break;
                    case 'q': b.castling |= 8; break;
                    default: return false;
                }
            }
        }

        // 4) Ô bắt tốt qua đường
        if (ep != "-") {
            if (ep.size() != 2 || ep[0] < 'a' || ep[0] > 'h' || ep[1] < '1' || ep[1] > '8')
                return false;
            b.ep_square = (ep[1] - '1') * 8 + (ep[0] - 'a');
        }

        // 5) Bộ đếm (không bắt buộc)
        int h, f;
        if (in >> h) b.halfmove = h;
        if (in >> f) b.fullmove = f;

        // Mỗi bên phải có đúng 1 vua
        if (popcount(b.king & b.white) != 1 || popcount(b.king & b.black) != 1) return false;

        b.key = b.compute_key();
        *this = b;
        return true;
    }

    // ------------------------------------------------------------------
    //  PGN
    // ------------------------------------------------------------------
    // Đọc PGN (có thể có tag, chú thích {...}, ;..., biến thể (...), NAG $n),
    // rồi chơi tất cả các nước từ thế khởi đầu (hoặc tag [FEN "..."] nếu có).
    // Trả về false (và giữ nguyên bàn cờ) nếu có nước đi không hợp lệ.
    bool pgn_setposition(const std::string& pgn) {
        std::string text, fen;
        const size_t n = pgn.size();
        size_t i = 0;
        int depth = 0;
        bool bol = true;  // đang ở đầu dòng

        while (i < n) {
            char c = pgn[i];
            if (c == '{') {
                size_t e = pgn.find('}', i);
                i = (e == std::string::npos) ? n : e + 1;
                text += ' ';
                bol = false;
                continue;
            }
            if (c == ';' || (c == '%' && bol)) {
                size_t e = pgn.find('\n', i);
                i = (e == std::string::npos) ? n : e;
                continue;
            }
            if (bol && c == '[' && depth == 0) {
                size_t e = pgn.find('\n', i);
                if (e == std::string::npos) e = n;
                std::string line = pgn.substr(i, e - i);
                if (line.compare(0, 4, "[FEN") == 0) {
                    size_t q1 = line.find('"'), q2 = line.rfind('"');
                    if (q1 != std::string::npos && q2 > q1)
                        fen = line.substr(q1 + 1, q2 - q1 - 1);
                }
                i = e;
                continue;
            }
            if (c == '(') { depth++; i++; bol = false; continue; }
            if (c == ')') { if (depth > 0) depth--; i++; bol = false; continue; }

            if (depth == 0) text += c;
            if (c == '\n') bol = true;
            else if (!std::isspace((unsigned char)c)) bol = false;
            i++;
        }

        board b;
        b.reset();
        if (!(fen.empty() ? b.fen_setposition() : b.fen_setposition(fen))) return false;

        std::istringstream in(text);
        std::string tok;
        while (in >> tok) {
            if (tok[0] == '$') continue;
            if (tok == "1-0" || tok == "0-1" || tok == "1/2-1/2" || tok == "*") break;

            // Bỏ số thứ tự nước đi: "12." / "12..." / "12.e4"
            size_t p = 0;
            while (p < tok.size() && std::isdigit((unsigned char)tok[p])) p++;
            if (p > 0 && p < tok.size() && tok[p] == '.') tok.erase(0, p);
            else if (p == tok.size()) continue;
            tok.erase(0, tok.find_first_not_of('.'));
            if (tok.empty()) continue;

            if (!b.apply_san(tok)) return false;
        }

        *this = b;
        return true;
    }

    // ------------------------------------------------------------------
    //  Xuất FEN (để kiểm tra / debug)
    // ------------------------------------------------------------------
    std::string to_fen() const {
        std::string s;
        for (int r = 7; r >= 0; r--) {
            int empty = 0;
            for (int f = 0; f < 8; f++) {
                int sq = r * 8 + f;
                char t = type_at(sq);
                if (!t) { empty++; continue; }
                if (empty) { s += (char)('0' + empty); empty = 0; }
                s += is_white_at(sq) ? (char)std::toupper((unsigned char)t) : t;
            }
            if (empty) s += (char)('0' + empty);
            if (r) s += '/';
        }
        s += white_to_move ? " w " : " b ";
        if (!castling) s += '-';
        else {
            if (castling & 1) s += 'K';
            if (castling & 2) s += 'Q';
            if (castling & 4) s += 'k';
            if (castling & 8) s += 'q';
        }
        s += ' ';
        if (ep_square < 0) s += '-';
        else { s += (char)('a' + ep_square % 8); s += (char)('1' + ep_square / 8); }
        s += ' ' + std::to_string(halfmove) + ' ' + std::to_string(fullmove);
        return s;
    }

    // ==================================================================
    //  Hàm hỗ trợ
    // ==================================================================
    static bool has(u64 b, int sq) { return ((b >> sq) & 1ULL) != 0; }

    static int popcount(u64 x) { return attacks::popcnt(x); }
    static int lsb(u64 x)      { return attacks::lsb(x); }

    // Đi từ ô sq theo (df, dr); trả -1 nếu ra khỏi bàn cờ
    static int step(int sq, int df, int dr) {
        int f = sq % 8 + df, r = sq / 8 + dr;
        return (f < 0 || f > 7 || r < 0 || r > 7) ? -1 : r * 8 + f;
    }

    // t: 'p','n','b','r','q','k'
    u64* bb_of(char t) {
        int i = piece_index(t);
        return i ? &pcs[i - 1] : nullptr;
    }

    char type_at(int sq) const {
        static const char CH[7] = {0, 'p', 'n', 'b', 'r', 'q', 'k'};
        return CH[mb[sq]];
    }

    bool is_white_at(int sq) const { return has(white, sq); }

    void put(int sq, char t, bool is_white) {
        u64 m = 1ULL << sq;
        int i = piece_index(t);
        pcs[i - 1] |= m;
        mb[sq] = (signed char)i;
        if (is_white) white |= m; else black |= m;
    }

    void remove(int sq) {
        u64 m = ~(1ULL << sq);
        for (int i = 0; i < 6; i++) pcs[i] &= m;
        white &= m; black &= m;
        mb[sq] = 0;
    }

    static u64 knight_attacks(int sq) { return attacks::T.knight[sq]; }
    static u64 king_attacks(int sq)   { return attacks::T.king[sq]; }

    static u64 slide_attacks(int sq, u64 occ, bool diagonal, bool straight) {
        u64 r = 0;
        if (diagonal) r |= attacks::bishop_attacks(sq, occ);
        if (straight) r |= attacks::rook_attacks(sq, occ);
        return r;
    }

    // Tất cả quân (cả hai màu) tấn công ô sq, với bảng chiếm đóng occ cho trước
    u64 attackers_to(int sq, u64 occ) const {
        using namespace attacks;
        return (T.pawn[1][sq] & pawn & white) | (T.pawn[0][sq] & pawn & black)
             | (T.knight[sq] & knight)
             | (T.king[sq] & king)
             | (bishop_attacks(sq, occ) & (bishop | queen))
             | (rook_attacks(sq, occ)   & (rook   | queen));
    }

    // Ô sq có bị bên by_white tấn công không?
    bool square_attacked(int sq, bool by_white) const {
        using namespace attacks;
        const u64 side = by_white ? white : black;
        // Tốt của bên by_white tấn công ô sq nằm ở các ô mà một tốt màu ngược lại đặt tại sq sẽ tấn công tới
        if (T.pawn[by_white ? 1 : 0][sq] & pawn & side) return true;
        if (T.knight[sq] & knight & side) return true;
        if (T.king[sq] & king & side) return true;
        const u64 occ = white | black;
        if (bishop_attacks(sq, occ) & (bishop | queen) & side) return true;
        if (rook_attacks(sq, occ) & (rook | queen) & side) return true;
        return false;
    }

    bool in_check(bool is_white) const {
        u64 k = king & (is_white ? white : black);
        if (!k) return false;
        return square_attacked(lsb(k), !is_white);
    }

    // ------------------------------------------------------------------
    //  Zobrist
    // ------------------------------------------------------------------
    // Khóa ô bắt tốt qua đường: chỉ tính khi có tốt của bên đi thật sự bắt được
    // (giúp phát hiện lặp thế đúng luật và tăng tỉ lệ trúng bảng băm).
    u64 ep_key() const {
        if (ep_square < 0) return 0;
        u64 capturers = attacks::T.pawn[white_to_move ? 1 : 0][ep_square]
                      & pawn & (white_to_move ? white : black);
        return capturers ? attacks::T.zep[ep_square & 7] : 0;
    }

    u64 compute_key() const {
        using namespace attacks;
        u64 k = 0;
        for (int sq = 0; sq < 64; sq++) {
            int pt = mb[sq];
            if (pt) k ^= T.zpsq[is_white_at(sq) ? 0 : 1][pt - 1][sq];
        }
        if (!white_to_move) k ^= T.zside;
        k ^= T.zcastle[castling & 15];
        k ^= ep_key();
        return k;
    }

    // Nước đi "bỏ lượt" (dùng cho null-move pruning)
    void apply_null() {
        key ^= ep_key();
        ep_square = -1;
        key ^= attacks::T.zside;
        white_to_move = !white_to_move;
        halfmove++;
    }

    // Thực hiện nước đi (giả định đã hợp lệ về mặt hình học). promo: 'q','r','b','n' hoặc 0.
    void apply_move(int from, int to, char promo) {
        using namespace attacks;
        const bool w   = has(white, from);
        const int  pt  = mb[from];
        const int  cap = mb[to];
        const int  c   = w ? 0 : 1;
        const u64  fm  = 1ULL << from;
        const u64  tm  = 1ULL << to;
        u64& own = w ? white : black;
        u64& opp = w ? black : white;

        const bool ep_capture = (pt == PAWN && to == ep_square && !cap && (from & 7) != (to & 7));

        // Gỡ khóa của trạng thái cũ (ô bắt qua đường, quyền nhập thành)
        key ^= ep_key();
        key ^= T.zcastle[castling & 15];

        if (cap) {
            pcs[cap - 1] &= ~tm;
            opp &= ~tm;
            key ^= T.zpsq[c ^ 1][cap - 1][to];
        }
        if (ep_capture) {
            int csq = w ? to - 8 : to + 8;
            u64 cm = 1ULL << csq;
            pcs[PAWN - 1] &= ~cm;
            opp &= ~cm;
            mb[csq] = 0;
            key ^= T.zpsq[c ^ 1][PAWN - 1][csq];
        }

        // Di chuyển quân
        const int npt = promo ? piece_index(promo) : pt;
        pcs[pt - 1] &= ~fm;
        own &= ~fm;
        mb[from] = 0;
        key ^= T.zpsq[c][pt - 1][from];

        pcs[npt - 1] |= tm;
        own |= tm;
        mb[to] = (signed char)npt;
        key ^= T.zpsq[c][npt - 1][to];

        // Nhập thành: di chuyển thêm xe
        if (pt == KING && std::abs(to - from) == 2) {
            int rook_from = (to > from) ? from + 3 : from - 4;
            int rook_to   = (from + to) / 2;
            u64 rf = 1ULL << rook_from, rt = 1ULL << rook_to;
            rook &= ~rf; own &= ~rf; mb[rook_from] = 0;
            rook |= rt;  own |= rt;  mb[rook_to] = ROOK;
            key ^= T.zpsq[c][ROOK - 1][rook_from] ^ T.zpsq[c][ROOK - 1][rook_to];
        }

        // Cập nhật quyền nhập thành
        int sqs[2] = {from, to};
        for (int k = 0; k < 2; k++) {
            switch (sqs[k]) {
                case 0:  castling &= ~2;  break;  // a1
                case 7:  castling &= ~1;  break;  // h1
                case 4:  castling &= ~3;  break;  // e1
                case 56: castling &= ~8;  break;  // a8
                case 63: castling &= ~4;  break;  // h8
                case 60: castling &= ~12; break;  // e8
                default: break;
            }
        }

        ep_square = (pt == PAWN && std::abs(to - from) == 16) ? (from + to) / 2 : -1;
        halfmove  = (pt == PAWN || cap || ep_capture) ? 0 : halfmove + 1;
        if (!w) fullmove++;
        white_to_move = !w;

        // Gắn khóa của trạng thái mới
        key ^= T.zcastle[castling & 15];
        key ^= T.zside;
        key ^= ep_key();
    }

    // Quân loại t ở ô from có thể đi tới ô to không (chưa xét chiếu vua)?
    bool can_reach(int from, int to, char t, bool w) const {
        u64 occ = white | black;
        u64 own = w ? white : black;
        if (has(own, to)) return false;
        switch (t) {
            case 'n': return has(knight_attacks(from), to);
            case 'k': return has(king_attacks(from), to);
            case 'b': return has(slide_attacks(from, occ, true, false), to);
            case 'r': return has(slide_attacks(from, occ, false, true), to);
            case 'q': return has(slide_attacks(from, occ, true, true), to);
            case 'p': {
                int dir = w ? 1 : -1;
                int ff = from % 8, tf = to % 8, fr = from / 8, tr = to / 8;
                if (ff == tf && tr - fr == dir) return !has(occ, to);
                if (ff == tf && tr - fr == 2 * dir && fr == (w ? 1 : 6))
                    return !has(occ, to) && !has(occ, from + 8 * dir);
                if (std::abs(ff - tf) == 1 && tr - fr == dir)
                    return has(occ, to) || to == ep_square;
                return false;
            }
        }
        return false;
    }

    // Thực hiện một nước đi dạng SAN (Nf3, exd5, O-O, e8=Q+, ...)
    bool apply_san(std::string s) {
        while (!s.empty() && std::strchr("+#!?", s[s.size() - 1])) s.erase(s.size() - 1);
        if (s.empty()) return false;

        bool w = white_to_move;

        // Nhập thành
        if (s == "O-O" || s == "0-0" || s == "O-O-O" || s == "0-0-0") {
            bool kingside = (s.size() == 3);
            int back = w ? 0 : 56;
            int from = back + 4;
            int to   = back + (kingside ? 6 : 2);
            int rk   = back + (kingside ? 7 : 0);
            if (type_at(from) != 'k' || is_white_at(from) != w) return false;
            if (type_at(rk) != 'r'   || is_white_at(rk)   != w) return false;
            apply_move(from, to, 0);
            return true;
        }

        // Loại quân
        char t = 'p';
        size_t b = 0;
        if (std::strchr("NBRQK", s[0])) { t = (char)std::tolower((unsigned char)s[0]); b = 1; }

        // Phong cấp: "=Q" hoặc "Q" ở cuối
        char promo = 0;
        size_t e = s.size();
        size_t eq = s.find('=');
        if (eq != std::string::npos) {
            if (eq + 1 >= s.size()) return false;
            promo = (char)std::tolower((unsigned char)s[eq + 1]);
            e = eq;
        } else if (t == 'p' && e >= 1 && std::strchr("QRBN", s[e - 1])) {
            promo = (char)std::tolower((unsigned char)s[e - 1]);
            e--;
        }
        if (promo && !std::strchr("nbrq", promo)) return false;
        if (e < b + 2) return false;

        // Ô đích
        int tf = s[e - 2] - 'a', tr = s[e - 1] - '1';
        if (tf < 0 || tf > 7 || tr < 0 || tr > 7) return false;
        int to = tr * 8 + tf;

        // Phần giữa: thông tin phân biệt (file/rank xuất phát) và 'x'
        int df = -1, dr = -1;
        for (size_t k = b; k < e - 2; k++) {
            char c = s[k];
            if (c == 'x' || c == ':') continue;
            else if (c >= 'a' && c <= 'h') df = c - 'a';
            else if (c >= '1' && c <= '8') dr = c - '1';
            else return false;
        }
        if (t == 'p' && df < 0) df = tf;  // tốt đi thẳng

        // Tìm quân đi hợp lệ duy nhất
        u64 own = (w ? white : black) & *bb_of(t);
        int found = -1;
        for (int from = 0; from < 64; from++) {
            if (!has(own, from)) continue;
            if (df >= 0 && from % 8 != df) continue;
            if (dr >= 0 && from / 8 != dr) continue;
            if (!can_reach(from, to, t, w)) continue;

            board c = *this;
            c.apply_move(from, to, promo);
            if (c.in_check(w)) continue;  // bị ghim / để vua bị chiếu

            if (found >= 0) return false;  // mơ hồ
            found = from;
        }
        if (found < 0) return false;

        apply_move(found, to, promo);
        return true;
    }
};