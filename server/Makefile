# xyzt-fds-game-backend 服务器构建
# 依赖：g++ (C++23)、libpq-dev（PostgreSQL）、libsodium-dev（Argon2id）、libssl-dev（RSA-OAEP）、libzstd-dev（Zstd 压缩库）
CXX ?= g++
PG_INC := $(shell pg_config --includedir)
PG_LIB := $(shell pg_config --libdir)
CXXFLAGS := -std=c++23 -O2 -Wall -Isrc -I$(PG_INC)
LDFLAGS := -L$(PG_LIB) -lpq -lsodium -lcrypto -lzstd -pthread

SRC := $(shell find src -name '*.cpp')
BIN := xyzt-server

$(BIN): $(SRC) $(shell find src -name '*.h')
	$(CXX) $(CXXFLAGS) -o $@ $(SRC) $(LDFLAGS)

run: $(BIN)
	cd .. && server/$(BIN) config/server.conf

clean:
	rm -f $(BIN)

.PHONY: run clean
