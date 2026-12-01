#pragma once

#include "board.h"

// Đánh giá bàn cờ theo góc nhìn của bên đang đi.
// Giá trị dương nghĩa là bên đang đi đang dẫn trước (đơn vị centipawn).
int evaluate(const board& b);

// Giá trị vật chất (centipawn) của một loại quân: 'p','n','b','r','q'.
// Trả về 0 cho quân còn lại (vua) hoặc ký tự không hợp lệ.
int piece_value(char t);
