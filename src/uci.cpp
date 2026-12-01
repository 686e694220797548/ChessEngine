// uci.cpp
//
// Lớp giao thức UCI (Universal Chess Interface) nối các thành phần:
//   board.h (bàn cờ/FEN/SAN), Movegen.h (sinh nước đi),
//   Minimax.cpp (tìm kiếm alpha-beta + quiescence), eval.cpp (thế cờ).
//
// Quy ước stdout: mỗi dòng lệnh phản hồi được flush ngay để GUI đọc kịp.

#include "uci.h"
#include "board.h"
#include "Movegen.h"
#include "minimax.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

board g_pos;
std::vector<move> g_history;
std::vector<unsigned long long> g_keys;   // khóa Zobrist của các thế TRƯỚC thế hiện tại

std::thread           g_worker;
std::atomic<bool>     g_stop{false};
std::atomic<bool>     g_quit{false};
SearchResult          g_result;

// ---------------------------------------------------------------------
//  Tiện ích chuỗi
// ---------------------------------------------------------------------
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string w;
    while (iss >> w) out.push_back(w);
    return out;
}

bool to_int(const std::string& s, int& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    long x = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str()) return false;
    v = (int)x;
    return true;
}

// ---------------------------------------------------------------------
//  Chuyển đổi nước đi <-> chuỗi UCI (vd: e2e4, e7e8q)
// ---------------------------------------------------------------------
std::string square_uci(int sq) {
    std::string s;
    s += (char)('a' + sq % 8);
    s += (char)('1' + sq / 8);
    return s;
}

std::string move_uci(const move& m) {
    std::string s = square_uci(m.from) + square_uci(m.to);
    if (m.promo) s += m.promo;
    return s;
}

// Tìm nước đi hợp lệ khớp chuỗi UCI trên thế cờ hiện tại.
bool parse_move(const board& b, const std::string& tok, move& out) {
    if (tok.size() < 4) return false;
    int f0 = tok[0] - 'a', r0 = tok[1] - '1';
    int f1 = tok[2] - 'a', r1 = tok[3] - '1';
    if (f0 < 0 || f0 > 7 || r0 < 0 || r0 > 7 ||
        f1 < 0 || f1 > 7 || r1 < 0 || r1 > 7) return false;

    char promo = 0;
    if (tok.size() >= 5) {
        char c = (char)std::tolower((unsigned char)tok[4]);
        if (c == 'q' || c == 'r' || c == 'b' || c == 'n') promo = c;
        else return false;
    }

    int from = r0 * 8 + f0;
    int to   = r1 * 8 + f1;
    std::vector<move> moves = generate_legal_moves(b);
    for (const move& m : moves) {
        if (m.from == from && m.to == to && m.promo == promo) {
            out = m;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------
//  Xuất dòng info / bestmove
// ---------------------------------------------------------------------
void print_info(const SearchInfo& info) {
    std::cout << "info depth " << info.depth;

    if (info.mate) {
        int m = info.score > 0 ? (MATE_SCORE - info.score + 1) / 2
                               : -(MATE_SCORE + info.score + 1) / 2;
        if (!g_pos.white_to_move) m = -m;
        std::cout << " score mate " << m;
    } else {
        int cp = g_pos.white_to_move ? info.score : -info.score;
        std::cout << " score cp " << cp;
    }

    std::cout << " time " << info.time_ms
              << " nodes " << info.nodes
              << " nps " << (info.time_ms > 0 ? info.nodes * 1000 / info.time_ms : info.nodes)
              << " hashfull " << info.hashfull
              << " pv";
    for (const move& m : info.pv) std::cout << ' ' << move_uci(m);
    std::cout << '\n';
    std::cout.flush();
}

void emit_bestmove() {
    if (g_result.best.from < 0) {
        std::cout << "bestmove 0000\n";
    } else {
        std::cout << "bestmove " << move_uci(g_result.best) << '\n';
    }
    std::cout.flush();
}

// ---------------------------------------------------------------------
//  Vòng đời tìm kiếm (chạy trên luồng riêng để lệnh stop không bị kẹt)
// ---------------------------------------------------------------------
void join_worker() {
    if (g_worker.joinable()) g_worker.join();
}

void start_search(const SearchLimits& lim) {
    join_worker();
    g_stop.store(false);
    g_result = SearchResult();
    board root = g_pos;
    SearchLimits lim2 = lim;
    lim2.history = g_keys;
    g_worker = std::thread([root, lim2]() {
        g_result = search(root, lim2, g_stop, print_info);
        if (!g_quit.load()) emit_bestmove();
    });
}

// ---------------------------------------------------------------------
//  Xử lý lệnh
// ---------------------------------------------------------------------
void cmd_uci() {
    std::cout << "id name MyChessEngine\n";
    std::cout << "id author Local\n";
    std::cout << "option name Threads type spin default 1 min 1 max 1\n";
    std::cout << "option name Hash type spin default 64 min 1 max 4096\n";
    std::cout << "uciok\n";
    std::cout.flush();
}

void cmd_position(const std::vector<std::string>& t) {
    // t = position [startpos | fen <fen...>] [moves <m1> <m2> ...]
    size_t i = 1;
    if (i >= t.size()) return;

    if (t[i] == "startpos") {
        g_pos.fen_setposition();
        ++i;
    } else if (t[i] == "fen") {
        ++i;
        std::string fen;
        while (i < t.size() && t[i] != "moves") {
            if (!fen.empty()) fen += ' ';
            fen += t[i++];
        }
        if (!g_pos.fen_setposition(fen)) {
            std::cout << "info string Invalid FEN: " << fen << '\n';
            std::cout.flush();
            return;
        }
    } else {
        return;
    }
    g_history.clear();
    g_keys.clear();

    if (i < t.size() && t[i] == "moves") {
        ++i;
        for (; i < t.size(); ++i) {
            move m;
            if (!parse_move(g_pos, t[i], m)) {
                std::cout << "info string Illegal move: " << t[i] << '\n';
                std::cout.flush();
                break;
            }
            g_keys.push_back(g_pos.key);
            g_pos.apply_move(m.from, m.to, m.promo);
            g_history.push_back(m);
        }
    }
}

void cmd_go(const std::vector<std::string>& t) {
    SearchLimits lim;
    bool has_depth = false, has_time = false;

    for (size_t i = 1; i < t.size(); ++i) {
        const std::string& k = t[i];
        int v = 0;
        if (k == "depth") {
            has_depth = true;
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.max_depth = v; ++i; }
        } else if (k == "movetime") {
            has_time = true;
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.movetime_ms = v; ++i; }
        } else if (k == "wtime") {
            has_time = true;
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.wtime = v; ++i; }
        } else if (k == "btime") {
            has_time = true;
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.btime = v; ++i; }
        } else if (k == "winc") {
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.winc = v; ++i; }
        } else if (k == "binc") {
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.binc = v; ++i; }
        } else if (k == "movestogo") {
            if (i + 1 < t.size() && to_int(t[i + 1], v)) { lim.movestogo = v; ++i; }
        } else if (k == "nodes") {
            if (i + 1 < t.size()) {
                lim.max_nodes = std::strtoll(t[i + 1].c_str(), nullptr, 10);
                ++i;
            }
        } else if (k == "infinite") {
            lim.infinite = true;
        } else if (k == "ponder") {
            // Không hỗ trợ suy nghĩ trước: bỏ qua token.
        } else if (k == "searchmoves") {
            while (i + 1 < t.size()) ++i;  // danh sách nước đi: engine chưa lọc, bỏ qua
        }
    }

    // Lệnh "go" trống: mặc định tìm ở độ sâu 10 cho an toàn.
    if (!has_depth && !has_time && !lim.infinite && lim.max_nodes == 0)
        lim.max_depth = 10;

    start_search(lim);
}

void cmd_stop() {
    g_stop.store(true);
    join_worker();
}

// "bench [depth]": tìm kiếm cố định độ sâu trên bộ thế chuẩn, in tổng nút và nps.
// Kết quả số nút là tất định -> dùng để kiểm tra mọi thay đổi có làm đổi hành vi search không.
void cmd_bench(const std::vector<std::string>& t) {
    int depth = 10;
    if (t.size() > 1) to_int(t[1], depth);

    static const char* FENS[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 0 9",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1",
        "8/8/4k3/8/2p5/8/B2P2K1/8 w - - 0 1",
        "r1b2rk1/2q1b1pp/p2ppn2/1p6/3QP3/1BN1B3/PPP3PP/R4RK1 w - - 0 1",
    };

    long long total_nodes = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (const char* fen : FENS) {
        board b;
        b.fen_setposition(fen);
        tt_clear();
        SearchLimits lim;
        lim.max_depth = depth;
        std::atomic<bool> stop{false};
        SearchResult r = search(b, lim, stop, nullptr);
        total_nodes += r.nodes;
        std::cout << "info string bench " << fen << " -> " << move_uci(r.best)
                  << " nodes " << r.nodes << '\n';
    }
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - t0).count();
    if (ms < 1) ms = 1;
    std::cout << "Nodes searched: " << total_nodes << '\n'
              << "Time (ms)     : " << ms << '\n'
              << "Nodes/second  : " << total_nodes * 1000 / ms << '\n';
    std::cout.flush();
}

}  // namespace

int run_uci_loop() {
    g_pos.fen_setposition();

    std::string line;
    while (std::getline(std::cin, line)) {
        std::string s = trim(line);
        if (s.empty()) continue;

        std::vector<std::string> tok = split(s);
        const std::string& cmd = tok[0];

        if (cmd == "uci") {
            cmd_uci();
        } else if (cmd == "isready") {
            std::cout << "readyok\n";
            std::cout.flush();
        } else if (cmd == "ucinewgame") {
            join_worker();
            g_stop.store(false);
            g_pos.fen_setposition();
            g_history.clear();
            g_keys.clear();
            tt_clear();
        } else if (cmd == "position") {
            join_worker();
            cmd_position(tok);
        } else if (cmd == "go") {
            cmd_go(tok);
        } else if (cmd == "stop") {
            cmd_stop();
        } else if (cmd == "ponderhit") {
            cmd_stop();
        } else if (cmd == "setoption") {
            // setoption name Hash value <MB>; các tùy chọn khác được bỏ qua.
            join_worker();
            for (size_t i = 1; i + 1 < tok.size(); i++) {
                if (tok[i] == "name" && i + 1 < tok.size() && tok[i + 1] == "Hash") {
                    for (size_t j = i + 2; j + 1 < tok.size(); j++) {
                        int mb;
                        if (tok[j] == "value" && to_int(tok[j + 1], mb) && mb >= 1 && mb <= 4096) {
                            tt_resize((size_t)mb);
                            break;
                        }
                    }
                    break;
                }
            }
        } else if (cmd == "bench") {
            join_worker();
            cmd_bench(tok);
        } else if (cmd == "debug") {
            // on/off: bỏ qua.
        } else if (cmd == "quit") {
            g_quit.store(true);
            g_stop.store(true);
            break;
        }
        // register / các lệnh lạ: bỏ qua im lặng theo đặc tả UCI.
    }

    g_stop.store(true);
    join_worker();
    return 0;
}
