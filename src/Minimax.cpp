// Minimax.cpp
//
// Gồm hai phần:
//   1) API cũ giữ tương thích: minimax thuần và minimax + alpha-beta ở độ sâu cố định.
//   2) Engine tìm kiếm cho UCI (negamax):
//        - lặp sâu (iterative deepening) + aspiration window
//        - PVS (tìm kiếm cửa sổ rỗng) + bảng chuyển vị Zobrist
//        - sắp xếp nước đi: TT move > ăn quân tốt (SEE/MVV-LVA) > killer > history > ăn quân xấu
//        - null-move pruning, reverse futility, futility, late-move pruning, LMR
//        - mở rộng khi bị chiếu, quiescence (SEE + delta pruning), phát hiện lặp thế / luật 50 nước
//        - không cấp phát bộ nhớ trong vòng tìm kiếm (mảng cố định, PV tam giác)
//
// Điểm công bố ra ngoài (SearchInfo/SearchResult) luôn theo góc nhìn của TRẮNG;
// bên trong search dùng góc nhìn bên đang đi (negamax).

#include "board.h"
#include "Movegen.h"
#include "minimax.h"
#include "eval.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

typedef board::u64 u64;

const int INF  = 1000000;
const int MATE = 100000;
const int MAX_PLY = 128;
const int MATE_IN_MAX = MATE - 1000;   // |điểm| > MATE_IN_MAX nghĩa là điểm chiếu hết
const int NO_SCORE = INF + 1;

// evaluate() trả điểm theo bên đang đi -> đổi sang góc nhìn Trắng
int eval_white(const board& b) {
    int s = evaluate(b);
    return b.white_to_move ? s : -s;
}

// Điểm khi bên đang đi không còn nước đi
int no_moves_score(const board& b, int ply) {
    if (!b.in_check(b.white_to_move)) return 0;          // hết nước (hòa)
    return b.white_to_move ? -MATE + ply : MATE - ply;  // bị chiếu hết
}

// =====================================================================
//  1) API cũ (tương thích bản gốc)
// =====================================================================
int minimax(const board& b, int depth, int ply) {
    if (depth == 0) return eval_white(b);

    std::vector<move> moves = generate_legal_moves(b);
    if (moves.empty()) return no_moves_score(b, ply);

    if (b.white_to_move) {                       // MAX
        int best = -INF;
        for (size_t i = 0; i < moves.size(); i++) {
            board next = b;
            next.apply_move(moves[i].from, moves[i].to, moves[i].promo);
            int score = minimax(next, depth - 1, ply + 1);
            if (score > best) best = score;
        }
        return best;
    } else {                                     // MIN
        int best = INF;
        for (size_t i = 0; i < moves.size(); i++) {
            board next = b;
            next.apply_move(moves[i].from, moves[i].to, moves[i].promo);
            int score = minimax(next, depth - 1, ply + 1);
            if (score < best) best = score;
        }
        return best;
    }
}

int minimax_ab(const board& b, int depth, int alpha, int beta, int ply) {
    if (depth == 0) return eval_white(b);

    std::vector<move> moves = generate_legal_moves(b);
    if (moves.empty()) return no_moves_score(b, ply);

    if (b.white_to_move) {                       // MAX
        int best = -INF;
        for (size_t i = 0; i < moves.size(); i++) {
            board next = b;
            next.apply_move(moves[i].from, moves[i].to, moves[i].promo);
            int score = minimax_ab(next, depth - 1, alpha, beta, ply + 1);
            if (score > best)  best  = score;
            if (best > alpha)  alpha = best;
            if (alpha >= beta) break;
        }
        return best;
    } else {                                     // MIN
        int best = INF;
        for (size_t i = 0; i < moves.size(); i++) {
            board next = b;
            next.apply_move(moves[i].from, moves[i].to, moves[i].promo);
            int score = minimax_ab(next, depth - 1, alpha, beta, ply + 1);
            if (score < best) best = score;
            if (best < beta)  beta = best;
            if (alpha >= beta) break;
        }
        return best;
    }
}

// =====================================================================
//  2) Engine mới cho UCI
// =====================================================================

const move NO_MOVE = {-1, -1, 0};

inline bool valid(const move& m) { return m.from >= 0; }

// Giá trị quân theo chỉ số 0..6 (trống, tốt, mã, tượng, xe, hậu, vua)
const int PV_[7] = {0, 100, 320, 330, 500, 900, 20000};

// ---------------------------------------------------------------------
//  Bảng chuyển vị
// ---------------------------------------------------------------------
enum Bound : uint8_t { B_NONE = 0, B_UPPER = 1, B_LOWER = 2, B_EXACT = 3 };

struct TTEntry {
    uint32_t key;
    int32_t  score;
    int32_t  eval;
    uint16_t mv;
    uint8_t  depth;
    uint8_t  gb;      // 6 bit tuổi | 2 bit cận
    Bound   bound() const { return (Bound)(gb & 3); }
    uint8_t age()   const { return gb >> 2; }
};

struct TTBucket { TTEntry e[4]; };   // 64 byte = 1 cache line

inline uint16_t encode_move(const move& m) {
    if (!valid(m)) return 0;
    int p = 0;
    switch (m.promo) { case 'n': p = 1; break; case 'b': p = 2; break;
                       case 'r': p = 3; break; case 'q': p = 4; break; default: break; }
    return (uint16_t)(m.from | (m.to << 6) | (p << 12));
}
inline move decode_move(uint16_t v) {
    if (!v) return NO_MOVE;
    static const char P[5] = {0, 'n', 'b', 'r', 'q'};
    const int p = (v >> 12) & 7;
    return make_move(v & 63, (v >> 6) & 63, p <= 4 ? P[p] : 0);
}

class TranspositionTable {
public:
    ~TranspositionTable() { std::free(raw_); }

    void resize(size_t mb) {
        std::free(raw_);
        size_t bytes = (mb ? mb : 1) * 1024 * 1024;
        size_t n = 1;
        while (n * 2 * sizeof(TTBucket) <= bytes) n *= 2;
        count_ = n;
        raw_ = (unsigned char*)std::malloc(n * sizeof(TTBucket) + 64);
        uintptr_t a = ((uintptr_t)raw_ + 63) & ~(uintptr_t)63;
        buckets_ = (TTBucket*)a;
        clear();
    }
    void clear() {
        if (!buckets_) return;
        std::memset(buckets_, 0, count_ * sizeof(TTBucket));
        gen_ = 0;
    }
    void new_search() { gen_ = (uint8_t)((gen_ + 1) & 63); }

    TTEntry* probe(u64 key, bool& found) {
        TTBucket& bk = buckets_[key & (count_ - 1)];
        const uint32_t tag = (uint32_t)(key >> 32);
        for (int i = 0; i < 4; i++) {
            TTEntry& e = bk.e[i];
            if (e.bound() != B_NONE && e.key == tag) {
                e.gb = (uint8_t)((gen_ << 2) | e.bound());   // làm "tươi" tuổi
                found = true;
                return &e;
            }
        }
        found = false;
        TTEntry* r = &bk.e[0];
        int rv = value(*r);
        for (int i = 1; i < 4; i++) {
            int v = value(bk.e[i]);
            if (v < rv) { r = &bk.e[i]; rv = v; }
        }
        return r;
    }

    void store(TTEntry* e, u64 key, int score, int eval, int depth, Bound b, const move& m) {
        const uint32_t tag = (uint32_t)(key >> 32);
        uint16_t em = encode_move(m);
        if (e->bound() != B_NONE && e->key == tag) {
            if (!em) em = e->mv;   // giữ nước cũ nếu không có nước mới
            if (b != B_EXACT && depth + 3 < e->depth && e->age() == gen_) {
                e->mv = em;        // kết quả nông hơn nhiều: chỉ cập nhật nước đi
                return;
            }
        }
        e->key   = tag;
        e->score = score;
        e->eval  = eval;
        e->mv    = em;
        e->depth = (uint8_t)(depth < 0 ? 0 : (depth > 255 ? 255 : depth));
        e->gb    = (uint8_t)((gen_ << 2) | b);
    }

    int hashfull() const {
        if (!buckets_) return 0;
        int used = 0, samples = 0;
        for (size_t i = 0; i < 250 && i < count_; i++)
            for (int j = 0; j < 4; j++, samples++)
                if (buckets_[i].e[j].bound() != B_NONE && buckets_[i].e[j].age() == gen_) used++;
        return samples ? used * 1000 / samples : 0;
    }

private:
    int value(const TTEntry& e) const {
        if (e.bound() == B_NONE) return -100000;
        int age = (gen_ - e.age()) & 63;
        return (int)e.depth - 8 * age;
    }
    unsigned char* raw_    = nullptr;
    TTBucket*      buckets_ = nullptr;
    size_t         count_  = 0;
    uint8_t        gen_    = 0;
};

TranspositionTable g_tt;

struct TTInit { TTInit() { g_tt.resize(64); } } g_tt_init;

inline int score_to_tt(int s, int ply)   { return s >= MATE_IN_MAX ? s + ply : (s <= -MATE_IN_MAX ? s - ply : s); }
inline int score_from_tt(int s, int ply) { return s >= MATE_IN_MAX ? s - ply : (s <= -MATE_IN_MAX ? s + ply : s); }

// ---------------------------------------------------------------------
//  Bảng giảm độ sâu LMR
// ---------------------------------------------------------------------
int LMR_TABLE[64][64];
struct LmrInit {
    LmrInit() {
        for (int d = 1; d < 64; d++)
            for (int m = 1; m < 64; m++)
                LMR_TABLE[d][m] = (int)(0.75 + std::log((double)d) * std::log((double)m) / 2.25);
    }
} g_lmr_init;

// ---------------------------------------------------------------------
//  Static Exchange Evaluation: kết quả (centipawn) của chuỗi ăn - bị ăn trên ô đích.
//  Dương = bên đi lợi, âm = bên đi lỗ.
// ---------------------------------------------------------------------
int see(const board& b, const move& m) {
    using namespace attacks;
    const int  to = m.to, from = m.from;
    const int  mover  = b.mb[from];
    const int  victim = b.mb[to];
    const bool w = b.white_to_move;
    int gain[40];
    int d = 0;

    u64 occ = b.white | b.black;
    const bool ep = (mover == board::PAWN && to == b.ep_square && !victim && ((from ^ to) & 7));
    if (ep) { gain[0] = PV_[board::PAWN]; occ ^= 1ULL << (w ? to - 8 : to + 8); }
    else    { gain[0] = PV_[victim]; }

    int cur = mover;   // quân đang đứng trên ô đích (có thể bị ăn tiếp)
    if (m.promo) {
        cur = board::piece_index(m.promo);
        gain[0] += PV_[cur] - PV_[board::PAWN];
    }
    occ ^= 1ULL << from;

    u64 attackers = b.attackers_to(to, occ) & occ;
    const u64 diag = b.bishop | b.queen;
    const u64 orth = b.rook | b.queen;
    bool side_white = !w;   // bên sắp ăn lại

    auto least_valuable = [&](u64 sa, int& pt) -> u64 {
        for (int p = 1; p <= 6; p++) {
            u64 x = sa & b.pcs[p - 1];
            if (x) { pt = p; return x & (~x + 1); }
        }
        return 0;
    };

    int apiece = 0;
    u64 from_set = least_valuable(attackers & (side_white ? b.white : b.black), apiece);
    if (!from_set) return gain[0];

    do {
        d++;
        gain[d] = PV_[cur] - gain[d - 1];
        if (std::max(-gain[d - 1], gain[d]) < 0) break;
        occ ^= from_set;
        attackers ^= from_set;
        if (apiece == board::PAWN || apiece == board::BISHOP || apiece == board::QUEEN)
            attackers |= bishop_attacks(to, occ) & diag & occ;
        if (apiece == board::ROOK || apiece == board::QUEEN)
            attackers |= rook_attacks(to, occ) & orth & occ;
        cur = apiece;
        side_white = !side_white;
        from_set = least_valuable(attackers & (side_white ? b.white : b.black), apiece);
    } while (from_set);

    while (--d) gain[d - 1] = -std::max(-gain[d - 1], gain[d]);
    return gain[0];
}

// ---------------------------------------------------------------------
//  Bộ tìm kiếm
// ---------------------------------------------------------------------
struct Searcher {
    std::atomic<bool>& stop_flag;
    std::chrono::steady_clock::time_point deadline;
    bool      has_deadline = false;
    long long node_limit   = 0;

    long long nodes   = 0;
    bool      stopped = false;
    int       iter_depth = 0;

    // Khóa các thế đã đi qua: [lịch sử ván][đường đi tìm kiếm]
    std::vector<u64> keys;
    int kbase = 0;

    move killers[MAX_PLY + 4][2];
    int  hist[2][64][64];
    int  static_eval[MAX_PLY + 4];
    move pv[MAX_PLY + 4][MAX_PLY + 4];
    int  pv_len[MAX_PLY + 4];

    // Kết quả vòng lặp hiện tại ở gốc
    move root_prev_best = NO_MOVE;
    move root_best      = NO_MOVE;
    int  root_best_score = 0;

    explicit Searcher(std::atomic<bool>& stop) : stop_flag(stop) {
        std::memset(killers, 0xFF, sizeof(killers));   // from = to = -1 -> NO_MOVE
        for (int i = 0; i < MAX_PLY + 4; i++) { killers[i][0].promo = killers[i][1].promo = 0; }
        std::memset(hist, 0, sizeof(hist));
        for (int i = 0; i < MAX_PLY + 4; i++) { static_eval[i] = NO_SCORE; pv_len[i] = 0; }
    }

    void check_time() {
        if (iter_depth <= 1) return;   // độ sâu 1 luôn hoàn tất để có nước đi
        if (stop_flag.load(std::memory_order_relaxed)) { stopped = true; return; }
        if (has_deadline && std::chrono::steady_clock::now() >= deadline) { stopped = true; return; }
        if (node_limit && nodes >= node_limit) stopped = true;
    }

    bool is_repetition(const board& pos, int ply) const {
        const int idx = kbase + ply;
        const int lim = std::min(pos.halfmove, idx);
        for (int i = 2; i <= lim; i += 2)
            if (keys[idx - i] == pos.key) return true;
        return false;
    }

    static bool has_non_pawn_material(const board& pos, bool white) {
        return ((pos.knight | pos.bishop | pos.rook | pos.queen) & (white ? pos.white : pos.black)) != 0;
    }

    void update_history(bool white, const move& m, int bonus) {
        int& h = hist[white ? 0 : 1][(int)m.from][(int)m.to];
        h += bonus - h * std::abs(bonus) / 16384;
    }

    // Điểm sắp xếp nước đi cho search chính
    int score_move(const board& pos, const move& m, const move& ttm, int ply) const {
        if (m == ttm) return 10000000;
        const int attacker = pos.mb[(int)m.from];
        const int victim   = pos.mb[(int)m.to];
        const bool ep = (attacker == board::PAWN && m.to == pos.ep_square && !victim
                         && ((m.from ^ m.to) & 7));
        if (victim || ep) {
            const int v = victim ? victim : (int)board::PAWN;
            int s = 10 * PV_[v] - PV_[attacker];
            bool good = m.promo || PV_[v] >= PV_[attacker] || see(pos, m) >= 0;
            if (m.promo) s += PV_[board::piece_index(m.promo)];
            return (good ? 5000000 : -2000000) + s;
        }
        if (m.promo) return m.promo == 'q' ? 4900000 : -3000000;
        if (m == killers[ply][0]) return 3000000;
        if (m == killers[ply][1]) return 2900000;
        return hist[pos.white_to_move ? 0 : 1][(int)m.from][(int)m.to];
    }

    // ------------------------------------------------------------------
    //  Quiescence
    // ------------------------------------------------------------------
    int qsearch(const board& pos, int alpha, int beta, int ply, bool is_pv) {
        if ((++nodes & 1023) == 0) check_time();
        if (stopped) return 0;
        if (ply >= MAX_PLY - 1) return evaluate(pos);

        const bool white    = pos.white_to_move;
        const bool in_check = pos.in_check(white);
        const int  orig_alpha = alpha;

        bool found;
        TTEntry* tte = g_tt.probe(pos.key, found);
        move tt_move = NO_MOVE;
        int  tt_score = NO_SCORE, tt_eval = NO_SCORE;
        if (found) {
            tt_move  = decode_move(tte->mv);
            tt_score = score_from_tt(tte->score, ply);
            tt_eval  = tte->eval;
            const Bound b = tte->bound();
            if (!is_pv && (b == B_EXACT || (b == B_LOWER && tt_score >= beta)
                                         || (b == B_UPPER && tt_score <= alpha)))
                return tt_score;
        }

        int eval = NO_SCORE;
        int best = -INF;
        if (!in_check) {
            eval = (found && tt_eval != NO_SCORE) ? tt_eval : evaluate(pos);
            best = eval;
            if (best >= beta) {
                if (!found) g_tt.store(tte, pos.key, score_to_tt(best, ply), eval, 0, B_LOWER, NO_MOVE);
                return best;
            }
            if (best > alpha) alpha = best;
        }

        move list[MAX_MOVES];
        int  sc[MAX_MOVES];
        const int n = in_check ? generate_moves(pos, list) : generate_captures(pos, list);

        for (int i = 0; i < n; i++) {
            const move& m = list[i];
            if (m == tt_move) { sc[i] = 10000000; continue; }
            const int attacker = pos.mb[(int)m.from];
            const int victim   = pos.mb[(int)m.to];
            const bool ep = (attacker == board::PAWN && m.to == pos.ep_square && !victim
                             && ((m.from ^ m.to) & 7));
            int s = 0;
            if (victim || ep) s = 1000000 + 10 * PV_[victim ? victim : 1] - PV_[attacker];
            if (m.promo) s += 2000000;
            sc[i] = s;
        }

        move best_move = NO_MOVE;
        int legal = 0;

        for (int i = 0; i < n; i++) {
            // chọn nước điểm cao nhất
            int bi = i;
            for (int j = i + 1; j < n; j++) if (sc[j] > sc[bi]) bi = j;
            if (bi != i) { std::swap(list[i], list[bi]); std::swap(sc[i], sc[bi]); }
            const move m = list[i];

            if (!in_check && !m.promo) {
                const int victim = pos.mb[(int)m.to];
                const int vval = victim ? PV_[victim] : PV_[board::PAWN];  // bắt tốt qua đường
                // delta pruning: dù ăn được cũng không đủ để vươn tới alpha
                if (eval + vval + 200 <= alpha) continue;
                // bỏ các nước ăn quân thua lỗ
                if (vval < PV_[pos.mb[(int)m.from]] && see(pos, m) < 0) continue;
            }

            board next = pos;
            next.apply_move(m.from, m.to, m.promo);
            if (!is_legal_after(next, white)) continue;
            legal++;

            const int score = -qsearch(next, -beta, -alpha, ply + 1, is_pv);
            if (stopped) return 0;

            if (score > best) {
                best = score;
                if (score > alpha) {
                    alpha = score;
                    best_move = m;
                    if (alpha >= beta) break;
                }
            }
        }

        if (in_check && legal == 0) return -MATE + ply;

        const Bound bd = best >= beta ? B_LOWER : (best > orig_alpha ? B_EXACT : B_UPPER);
        g_tt.store(tte, pos.key, score_to_tt(best, ply), eval, 0, bd, best_move);
        return best;
    }

    // ------------------------------------------------------------------
    //  Tìm kiếm chính (negamax + PVS)
    // ------------------------------------------------------------------
    int search(const board& pos, int depth, int alpha, int beta, int ply,
               bool is_pv, bool allow_null) {
        pv_len[ply] = 0;
        if ((++nodes & 1023) == 0) check_time();
        if (stopped) return 0;

        const bool root     = (ply == 0);
        const bool white    = pos.white_to_move;
        const bool in_check = pos.in_check(white);

        if (!root) {
            if (pos.halfmove >= 100 || is_repetition(pos, ply)) return 0;
            if (ply >= MAX_PLY - 1) return in_check ? 0 : evaluate(pos);
            // mate distance pruning
            alpha = std::max(alpha, -MATE + ply);
            beta  = std::min(beta, MATE - ply - 1);
            if (alpha >= beta) return alpha;
        }

        if (in_check) depth++;   // mở rộng khi bị chiếu
        if (depth <= 0) return qsearch(pos, alpha, beta, ply, is_pv);

        const int orig_alpha = alpha;

        // ----- Bảng chuyển vị -----
        bool found;
        TTEntry* tte = g_tt.probe(pos.key, found);
        move tt_move = NO_MOVE;
        int  tt_score = NO_SCORE, tt_eval = NO_SCORE;
        Bound tt_bound = B_NONE;
        if (found) {
            tt_move  = decode_move(tte->mv);
            tt_score = score_from_tt(tte->score, ply);
            tt_eval  = tte->eval;
            tt_bound = tte->bound();
            if (!is_pv && !root && tte->depth >= depth
                && (tt_bound == B_EXACT || (tt_bound == B_LOWER && tt_score >= beta)
                                        || (tt_bound == B_UPPER && tt_score <= alpha)))
                return tt_score;
        }
        if (root && valid(root_prev_best)) tt_move = root_prev_best;

        // ----- Đánh giá tĩnh -----
        int eval = NO_SCORE, peval = NO_SCORE;
        if (!in_check) {
            eval = (found && tt_eval != NO_SCORE) ? tt_eval : evaluate(pos);
            peval = eval;
            if (found && tt_score != NO_SCORE
                && ((tt_bound == B_EXACT)
                    || (tt_bound == B_LOWER && tt_score > eval)
                    || (tt_bound == B_UPPER && tt_score < eval)))
                peval = tt_score;
        }
        static_eval[ply] = eval;
        const bool improving = !in_check && ply >= 2 && static_eval[ply - 2] != NO_SCORE
                               && eval > static_eval[ply - 2];

        killers[ply + 2][0] = killers[ply + 2][1] = NO_MOVE;

        // ----- Cắt tỉa trước khi duyệt nước đi (nút không phải PV, không bị chiếu) -----
        if (!is_pv && !in_check && std::abs(beta) < MATE_IN_MAX) {
            // Reverse futility: thế đã quá tốt so với beta
            if (depth <= 7 && peval - 85 * depth + (improving ? 60 : 0) >= beta)
                return peval;

            // Null move: nhường lượt mà vẫn >= beta thì gần như chắc chắn cắt được
            if (allow_null && depth >= 3 && peval >= beta && has_non_pawn_material(pos, white)) {
                const int R = 3 + depth / 4 + std::min(3, (peval - beta) / 200);
                board nb = pos;
                nb.apply_null();
                keys[kbase + ply + 1] = nb.key;
                const int s = -search(nb, depth - 1 - R, -beta, -beta + 1, ply + 1, false, false);
                if (stopped) return 0;
                if (s >= beta) return s >= MATE_IN_MAX ? beta : s;
            }
        }

        // Internal iterative reduction: không có nước băm thì giảm độ sâu
        if (depth >= 4 && !valid(tt_move)) depth--;

        // ----- Sinh và sắp xếp nước đi -----
        move list[MAX_MOVES];
        int  sc[MAX_MOVES];
        const int n = generate_moves(pos, list);
        {
            bool tt_ok = false;
            for (int i = 0; i < n; i++) if (list[i] == tt_move) { tt_ok = true; break; }
            if (!tt_ok) tt_move = NO_MOVE;   // nước băm không thuộc thế này (va chạm khóa)
        }
        for (int i = 0; i < n; i++) sc[i] = score_move(pos, list[i], tt_move, ply);

        int  best = -INF;
        move best_move = NO_MOVE;
        int  legal = 0;
        move quiets[64];
        int  nquiets = 0;
        const int side = white ? 0 : 1;

        for (int i = 0; i < n; i++) {
            int bi = i;
            for (int j = i + 1; j < n; j++) if (sc[j] > sc[bi]) bi = j;
            if (bi != i) { std::swap(list[i], list[bi]); std::swap(sc[i], sc[bi]); }
            const move m = list[i];

            const bool is_capture = pos.mb[(int)m.to] != 0
                || (pos.mb[(int)m.from] == board::PAWN && m.to == pos.ep_square
                    && ((m.from ^ m.to) & 7));
            const bool is_quiet = !is_capture && !m.promo;
            const bool is_killer = (m == killers[ply][0] || m == killers[ply][1]);

            // ----- Cắt tỉa nước đi (trước khi thực hiện) -----
            if (!root && best > -MATE_IN_MAX && legal > 0 && !in_check) {
                if (is_quiet) {
                    // Late move pruning
                    if (!is_pv && depth <= 7 && legal >= (4 + depth * depth) / (improving ? 1 : 2))
                        continue;
                    // Futility pruning
                    if (depth <= 6 && peval + 90 + 90 * depth <= alpha)
                        continue;
                } else if (is_capture && !m.promo && depth <= 5 && sc[i] < 0
                           && see(pos, m) < -100 * depth) {
                    continue;   // ăn quân lỗ nặng ở độ sâu thấp
                }
            }

            board next = pos;
            next.apply_move(m.from, m.to, m.promo);
            if (!is_legal_after(next, white)) continue;
            legal++;
            keys[kbase + ply + 1] = next.key;

            const bool gives_check = next.in_check(!white);
            const int  new_depth = depth - 1;

            int score;
            if (legal == 1) {
                score = -search(next, new_depth, -beta, -alpha, ply + 1, is_pv, true);
            } else {
                // Late move reductions cho nước im lặng
                int r = 0;
                if (depth >= 3 && is_quiet && !in_check) {
                    r = LMR_TABLE[std::min(depth, 63)][std::min(legal, 63)];
                    if (is_pv) r--;
                    if (!improving) r++;
                    if (is_killer) r--;
                    if (gives_check) r--;
                    r -= hist[side][(int)m.from][(int)m.to] / 6000;
                    if (r < 0) r = 0;
                    if (r > new_depth - 1) r = new_depth - 1;
                }
                score = -search(next, new_depth - r, -alpha - 1, -alpha, ply + 1, false, true);
                if (score > alpha && r > 0)
                    score = -search(next, new_depth, -alpha - 1, -alpha, ply + 1, false, true);
                if (score > alpha && score < beta)
                    score = -search(next, new_depth, -beta, -alpha, ply + 1, true, true);
            }
            if (stopped) return 0;

            if (is_quiet && nquiets < 64) quiets[nquiets++] = m;

            if (score > best) {
                best = score;
                if (score > alpha) {
                    best_move = m;
                    alpha = score;
                    if (root) { root_best = m; root_best_score = score; }
                    if (is_pv) {
                        pv[ply][0] = m;
                        const int len = pv_len[ply + 1];
                        for (int k = 0; k < len; k++) pv[ply][k + 1] = pv[ply + 1][k];
                        pv_len[ply] = len + 1;
                    }
                    if (alpha >= beta) {
                        if (is_quiet) {
                            if (!(killers[ply][0] == m)) {
                                killers[ply][1] = killers[ply][0];
                                killers[ply][0] = m;
                            }
                            const int bonus = std::min(2048, 24 * depth * depth + 32 * depth);
                            update_history(white, m, bonus);
                            for (int k = 0; k < nquiets - 1; k++) update_history(white, quiets[k], -bonus);
                        }
                        break;
                    }
                }
            }
        }

        if (legal == 0) return in_check ? -MATE + ply : 0;

        const Bound bd = best >= beta ? B_LOWER : (best > orig_alpha ? B_EXACT : B_UPPER);
        g_tt.store(tte, pos.key, score_to_tt(best, ply), eval, depth, bd, best_move);
        return best;
    }
};

}  // namespace

// ---------------------------------------------------------------------
//  Quản lý bảng chuyển vị (API công khai)
// ---------------------------------------------------------------------
void tt_resize(size_t megabytes) { g_tt.resize(megabytes); }
void tt_clear()                  { g_tt.clear(); }
int  tt_hashfull()               { return g_tt.hashfull(); }


// ---------------------------------------------------------------------
//  API cũ: tìm nước tốt nhất ở độ sâu cố định.
// ---------------------------------------------------------------------
move search_minimax(const board& b, int depth, bool use_alpha_beta, int* out_score) {
    move best = {-1, -1, 0};
    const bool maximizing = b.white_to_move;
    int best_score = maximizing ? -INF : INF;
    int alpha = -INF, beta = INF;

    std::vector<move> moves = generate_legal_moves(b);
    for (size_t i = 0; i < moves.size(); i++) {
        board next = b;
        next.apply_move(moves[i].from, moves[i].to, moves[i].promo);

        int score = use_alpha_beta ? minimax_ab(next, depth - 1, alpha, beta, 1)
                                   : minimax(next, depth - 1, 1);

        if (best.from < 0 || (maximizing ? score > best_score : score < best_score)) {
            best_score = score;
            best = moves[i];
            if (maximizing) { if (score > alpha) alpha = score; }
            else            { if (score < beta)  beta  = score; }
        }
    }

    if (out_score) *out_score = best_score;
    return best;
}

// ---------------------------------------------------------------------
//  API mới: iterative deepening cho UCI.
// ---------------------------------------------------------------------
SearchResult search(const board& root, const SearchLimits& lim,
                    std::atomic<bool>& stop,
                    const std::function<void(const SearchInfo&)>& on_info) {
    SearchResult res;

    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();

    std::vector<move> root_moves = generate_legal_moves(root);
    if (root_moves.empty()) return res;

    // Searcher khá lớn (bảng PV, history): cấp phát trên heap
    Searcher* S = new Searcher(stop);
    S->node_limit = lim.max_nodes;

    // Lập hạn thời gian
    if (!lim.infinite && lim.movetime_ms > 0) {
        S->deadline = t0 + std::chrono::milliseconds(
            (long long)(lim.movetime_ms * 0.96));
        S->has_deadline = true;
    } else if (!lim.infinite && (lim.wtime > 0 || lim.btime > 0)) {
        int side_time = root.white_to_move ? lim.wtime : lim.btime;
        int inc       = root.white_to_move ? lim.winc  : lim.binc;
        if (side_time > 0) {
            int st = lim.movestogo > 0 ? lim.movestogo : 30;
            long long budget = side_time / st + (long long)inc / 2;
            long long cap    = (long long)(side_time * 0.80);
            if (budget > cap) budget = cap;
            if (budget < 20)  budget = 20;
            S->deadline = t0 + std::chrono::milliseconds(budget);
            S->has_deadline = true;
        }
    }

    // Khóa lịch sử để phát hiện lặp thế
    S->keys = lim.history;
    S->kbase = (int)S->keys.size();
    S->keys.resize(S->kbase + MAX_PLY + 8, 0);
    S->keys[S->kbase] = root.key;

    g_tt.new_search();

    const int max_depth = lim.max_depth > 0 ? std::min(lim.max_depth, MAX_PLY - 2) : MAX_PLY - 2;

    // Dự phòng: luôn có một nước đi hợp lệ để trả về nếu bị dừng giữa chừng.
    res.best = root_moves[0];

    int prev_score = 0;   // theo góc nhìn bên đang đi

    for (int depth = 1; depth <= max_depth; depth++) {
        S->iter_depth = depth;
        if (depth > 1 && (stop.load(std::memory_order_relaxed)
                          || (S->has_deadline && clock::now() >= S->deadline)
                          || (lim.max_nodes && S->nodes >= lim.max_nodes)))
            break;

        S->root_best = NO_MOVE;
        int alpha = -INF, beta = INF, delta = 30;
        if (depth >= 5) {
            alpha = std::max(prev_score - delta, -INF);
            beta  = std::min(prev_score + delta, INF);
        }

        int score = 0;
        for (;;) {
            S->root_best = NO_MOVE;
            score = S->search(root, depth, alpha, beta, 0, true, false);
            if (S->stopped) break;
            if (score <= alpha) {            // fail low: nới cửa sổ xuống
                beta  = (alpha + beta) / 2;
                alpha = std::max(score - delta, -INF);
            } else if (score >= beta) {      // fail high: nới cửa sổ lên
                beta = std::min(score + delta, INF);
            } else {
                break;
            }
            delta += delta / 2;
        }

        // Nếu bị dừng giữa chừng nhưng đã có nước tốt hơn nước cũ thì vẫn dùng.
        if (valid(S->root_best)) {
            res.best = S->root_best;
            S->root_prev_best = S->root_best;
        }
        if (S->stopped) {
            if (valid(S->root_best)) { res.score = root.white_to_move ? S->root_best_score : -S->root_best_score; }
            break;
        }

        prev_score = score;
        res.depth = depth;
        res.score = root.white_to_move ? score : -score;
        res.nodes = S->nodes;
        res.mate  = std::abs(res.score) > MATE_SCORE - 1000;
        res.pv.assign(S->pv[0], S->pv[0] + S->pv_len[0]);
        if (!res.pv.empty() && valid(S->root_best)) res.best = S->root_best;

        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      clock::now() - t0).count();
        if (on_info) {
            SearchInfo info;
            info.depth    = depth;
            info.score    = res.score;
            info.mate     = res.mate;
            info.nodes    = S->nodes;
            info.time_ms  = ms;
            info.hashfull = g_tt.hashfull();
            info.pv       = res.pv;
            on_info(info);
        }

        if (res.mate) break;  // đã tìm thấy chiếu hết ở độ sâu này
    }

    res.nodes = S->nodes;
    delete S;
    return res;
}
