#pragma once

// tables.h
// Các bảng tra cứu dựng sẵn lúc khởi động chương trình:
//   - bảng tấn công của Mã / Vua / Tốt
//   - magic bitboard cho Xe và Tượng (tra bảng bằng 1 phép nhân + 1 phép dịch)
//   - khóa Zobrist để băm thế cờ (dùng cho bảng chuyển vị và phát hiện lặp thế)

#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace attacks {

typedef unsigned long long u64;

// ---------------------------------------------------------------------
//  Lệnh bit nhanh (1 lệnh CPU thay vì vòng lặp)
// ---------------------------------------------------------------------
#if defined(_MSC_VER)
inline int lsb(u64 x) { unsigned long i; _BitScanForward64(&i, x); return (int)i; }
inline int popcnt(u64 x) { return (int)__popcnt64(x); }
#else
inline int lsb(u64 x)    { return __builtin_ctzll(x); }
inline int popcnt(u64 x) { return __builtin_popcountll(x); }
#endif

// ---------------------------------------------------------------------
//  Bộ sinh số ngẫu nhiên xác định (cho magic và Zobrist)
// ---------------------------------------------------------------------
struct PRNG {
    u64 s;
    explicit PRNG(u64 seed) : s(seed) {}
    u64 rand64() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return s * 2685821657736338717ULL;
    }
    u64 sparse() { return rand64() & rand64() & rand64(); }
};

struct Magic {
    u64  mask;
    u64  magic;
    u64* table;
    int  shift;
};

struct Tables {
    u64 knight[64];
    u64 king[64];
    u64 pawn[2][64];   // pawn[c][sq] = các ô mà tốt màu c (0 = trắng, 1 = đen) ở sq tấn công
    Magic rook[64];
    Magic bishop[64];
    u64 rook_table[102400];
    u64 bishop_table[5248];

    // Zobrist
    u64 zpsq[2][6][64];
    u64 zcastle[16];
    u64 zep[8];
    u64 zside;

    Tables() {
        init_leapers();
        init_magics(rook,   rook_table,   true);
        init_magics(bishop, bishop_table, false);
        init_zobrist();
    }

private:
    // Quét tia (chậm) - chỉ dùng lúc khởi tạo
    static u64 slow_slide(int sq, u64 occ, bool rook_dirs) {
        static const int RD[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
        static const int BD[4][2] = {{1,1},{1,-1},{-1,1},{-1,-1}};
        const int (*d)[2] = rook_dirs ? RD : BD;
        u64 r = 0;
        for (int k = 0; k < 4; k++) {
            int f = sq % 8 + d[k][0], rk = sq / 8 + d[k][1];
            while (f >= 0 && f <= 7 && rk >= 0 && rk <= 7) {
                int t = rk * 8 + f;
                r |= 1ULL << t;
                if ((occ >> t) & 1ULL) break;
                f += d[k][0]; rk += d[k][1];
            }
        }
        return r;
    }

    void init_leapers() {
        static const int N[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        for (int sq = 0; sq < 64; sq++) {
            int f = sq % 8, r = sq / 8;
            u64 n = 0, k = 0, pw = 0, pb = 0;
            for (int i = 0; i < 8; i++) {
                int nf = f + N[i][0], nr = r + N[i][1];
                if (nf >= 0 && nf <= 7 && nr >= 0 && nr <= 7) n |= 1ULL << (nr * 8 + nf);
            }
            for (int df = -1; df <= 1; df++)
                for (int dr = -1; dr <= 1; dr++) {
                    if (!df && !dr) continue;
                    int nf = f + df, nr = r + dr;
                    if (nf >= 0 && nf <= 7 && nr >= 0 && nr <= 7) k |= 1ULL << (nr * 8 + nf);
                }
            for (int df = -1; df <= 1; df += 2) {
                int nf = f + df;
                if (nf < 0 || nf > 7) continue;
                if (r + 1 <= 7) pw |= 1ULL << ((r + 1) * 8 + nf);
                if (r - 1 >= 0) pb |= 1ULL << ((r - 1) * 8 + nf);
            }
            knight[sq] = n; king[sq] = k; pawn[0][sq] = pw; pawn[1][sq] = pb;
        }
    }

    static void init_magics(Magic* m, u64* table, bool is_rook) {
        static const u64 SEEDS[8] = {728, 10316, 55013, 32803, 12281, 15100, 16645, 255};
        static u64 occupancy[4096], reference[4096];
        static int epoch[4096];
        u64* next = table;

        for (int sq = 0; sq < 64; sq++) {
            int f = sq % 8, r = sq / 8;
            // Bỏ các ô rìa (không ảnh hưởng tới kết quả tấn công)
            u64 edges = ((0xFFULL | (0xFFULL << 56)) & ~(0xFFULL << (8 * r)))
                      | ((0x0101010101010101ULL | (0x0101010101010101ULL << 7))
                         & ~(0x0101010101010101ULL << f));
            Magic& mg = m[sq];
            mg.mask  = slow_slide(sq, 0, is_rook) & ~edges;
            mg.shift = 64 - popcnt(mg.mask);
            mg.table = next;

            int size = 0;
            u64 b = 0;
            do {  // Carry-Rippler: duyệt mọi tập con của mask
                occupancy[size] = b;
                reference[size] = slow_slide(sq, b, is_rook);
                size++;
                b = (b - mg.mask) & mg.mask;
            } while (b);
            next += size;

            for (int i = 0; i < size; i++) epoch[i] = 0;
            PRNG rng(SEEDS[r]);
            int cnt = 0;
            for (;;) {
                do { mg.magic = rng.sparse(); }
                while (popcnt((mg.mask * mg.magic) >> 56) < 6);

                bool ok = true;
                cnt++;
                for (int i = 0; i < size; i++) {
                    unsigned idx = (unsigned)((occupancy[i] * mg.magic) >> mg.shift);
                    if (epoch[idx] < cnt) {
                        epoch[idx] = cnt;
                        mg.table[idx] = reference[i];
                    } else if (mg.table[idx] != reference[i]) {
                        ok = false;
                        break;
                    }
                }
                if (ok) break;
            }
        }
    }

    void init_zobrist() {
        PRNG rng(1070372ULL);
        for (int c = 0; c < 2; c++)
            for (int p = 0; p < 6; p++)
                for (int s = 0; s < 64; s++) zpsq[c][p][s] = rng.rand64();
        for (int i = 0; i < 16; i++) zcastle[i] = rng.rand64();
        for (int i = 0; i < 8; i++)  zep[i] = rng.rand64();
        zside = rng.rand64();
    }
};

// Đối tượng toàn cục duy nhất (C++17 inline variable).
inline Tables T;

inline u64 rook_attacks(int sq, u64 occ) {
    const Magic& m = T.rook[sq];
    return m.table[((occ & m.mask) * m.magic) >> m.shift];
}
inline u64 bishop_attacks(int sq, u64 occ) {
    const Magic& m = T.bishop[sq];
    return m.table[((occ & m.mask) * m.magic) >> m.shift];
}
inline u64 queen_attacks(int sq, u64 occ) {
    return rook_attacks(sq, occ) | bishop_attacks(sq, occ);
}

}  // namespace attacks
