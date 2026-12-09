CC ?= gcc
CXX ?= g++

# В некоторых сборках GCC (как в этой системе) драйвер не находит cc1/cc1plus
# и заголовки libstdc++, если не передать -B и -I явно. Определяем это сами,
# чтобы Makefile оставался переносимым.
CXX_CC1PLUS := $(shell $(CXX) -print-prog-name=cc1plus 2>/dev/null)

ifeq ($(wildcard $(CXX_CC1PLUS)),)
GCC_LIBEXEC := $(patsubst %/,%,$(firstword $(wildcard /usr/libexec/gcc/*/*/)))
GCC_LIB := $(patsubst %/,%,$(firstword $(wildcard /usr/lib/gcc/*/*/)))
GCC_VER := $(notdir $(GCC_LIB))
CXX_INC := $(firstword $(wildcard /usr/include/c++/$(GCC_VER)) $(wildcard /usr/include/c++/*))
CXX_ARCH_INC := $(firstword $(wildcard /usr/include/*-linux-gnu/c++/$(GCC_VER)) $(wildcard /usr/include/*-linux-gnu/c++/*))
TOOLCHAIN ?= -B$(GCC_LIBEXEC) -B$(GCC_LIB) -I$(CXX_INC) -I$(CXX_ARCH_INC)
endif

CFLAGS ?= -O2 -Wall -Wextra
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
INCLUDES := -Isrc -Ithird_party -Ithird_party/nlohmann -Ithird_party/sqlite3
LDLIBS := -pthread

BIN := bin/edutrek-backend
OBJ := build/main.o build/api.o build/admin.o build/state.o build/db.o build/signal_filter.o \
       build/http.o build/redis.o build/sqlite3.o

all: $(BIN)

$(BIN): $(OBJ)
	@mkdir -p bin
	$(CXX) $(TOOLCHAIN) $(OBJ) -o $@ $(LDLIBS)

build/%.o: src/%.cpp
	@mkdir -p build
	$(CXX) $(TOOLCHAIN) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

# Амальгама SQLite — обычный C: собираем gcc, а не g++.
build/sqlite3.o: third_party/sqlite3/sqlite3.c third_party/sqlite3/sqlite3.h
	@mkdir -p build
	$(CC) $(TOOLCHAIN) $(CFLAGS) -w -c $< -o $@

test: $(BIN)
	$(CXX) $(TOOLCHAIN) $(CXXFLAGS) $(INCLUDES) tests/signal_test.cpp src/signal_filter.cpp -o build/signal_test
	./build/signal_test
	python3 tests/test_rssi_bridge.py
	python3 tests/smoke.py

clean:
	rm -rf build bin

.PHONY: all test clean
