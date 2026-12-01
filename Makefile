# =====================================================================
#  Makefile cho MyChessEngine
#
#  Mặc định (`make`) xây bản NATIVE tối ưu cho CPU của máy đang biên dịch:
#    -O3 -march=native -flto (liên kết toàn trình) - gỡ exception/RTTI...
#  Các mục phụ:
#    make perft       : công cụ kiểm tra sinh nước đi (perft)
#    make debug       : bản gỡ lỗi -O0 -g
#    make portable    : bản chạy được trên CPU x86-64 chung (không -march=native)
#    make clean       : xóa bản dựng
# =====================================================================

CXX      ?= g++
CXXSTD   := -std=c++17
WARN     := -Wall -Wextra -Wno-unused-parameter
INC      := -Isrc

BUILD    := build
TARGET   := chess_engine

SRCS     := $(wildcard src/*.cpp)
OBJS     := $(patsubst src/%.cpp,$(BUILD)/%.o,$(SRCS))

# --- Bản native hiệu suất cao nhất trên máy này ---------------------
NATIVE_FLAGS := -O3 -march=native -flto=auto -DNDEBUG \
                -funroll-loops -fomit-frame-pointer \
                -fno-exceptions -fno-rtti
NATIVE_LDFLAGS := -flto=auto -pthread

CXXFLAGS ?= $(CXXSTD) $(INC) $(WARN) $(NATIVE_FLAGS)
LDFLAGS  ?= $(NATIVE_LDFLAGS)

# Dùng mọi lõi CPU khi biên dịch
MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 2)

.PHONY: all clean perft debug portable

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) $(LDFLAGS) -o $@

$(BUILD)/%.o: src/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD):
	mkdir -p $(BUILD)

# --- Công cụ perft (loại main.cpp và uci.cpp vì trùng hàm main) ------
PERFT_OBJS := $(filter-out $(BUILD)/main.o $(BUILD)/uci.o,$(OBJS))

perft: $(PERFT_OBJS) tools/perft.cpp
	$(CXX) $(CXXFLAGS) tools/perft.cpp $(PERFT_OBJS) $(LDFLAGS) -o perft

# --- Bản gỡ lỗi ------------------------------------------------------
debug: clean
	$(MAKE) CXXFLAGS="$(CXXSTD) $(WARN) -O0 -g -fno-omit-frame-pointer" \
	        LDFLAGS="-pthread" $(TARGET)

# --- Bản khả di chuyển (x86-64 phổ thông, không bật lệnh CPU riêng) --
portable: clean
	$(MAKE) CXXFLAGS="$(CXXSTD) $(WARN) -O2 -march=x86-64-v2 -flto=auto -DNDEBUG \
	                  -fno-exceptions -fno-rtti" \
	        LDFLAGS="-flto=auto -pthread" $(TARGET)

clean:
	rm -rf $(BUILD) $(TARGET) perft
