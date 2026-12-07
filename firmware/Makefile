CXX ?= g++

# В некоторых сборках GCC драйвер не находит cc1plus без явного -B.
CXX_CC1PLUS := $(shell $(CXX) -print-prog-name=cc1plus 2>/dev/null)
ifeq ($(wildcard $(CXX_CC1PLUS)),)
GCC_LIBEXEC := $(patsubst %/,%,$(firstword $(wildcard /usr/libexec/gcc/*/*/)))
GCC_LIB := $(patsubst %/,%,$(firstword $(wildcard /usr/lib/gcc/*/*/)))
GCC_VER := $(notdir $(GCC_LIB))
CXX_INC := $(firstword $(wildcard /usr/include/c++/$(GCC_VER)) $(wildcard /usr/include/c++/*))
CXX_ARCH_INC := $(firstword $(wildcard /usr/include/*-linux-gnu/c++/$(GCC_VER)) $(wildcard /usr/include/*-linux-gnu/c++/*))
TOOLCHAIN ?= -B$(GCC_LIBEXEC) -B$(GCC_LIB) -I$(CXX_INC) -I$(CXX_ARCH_INC)
endif

CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror

test: build/events build/queue
	./build/events
	./build/queue
	@echo "firmware tests: OK"

build/events: tests/events.cpp
	@mkdir -p build
	$(CXX) $(TOOLCHAIN) $(CXXFLAGS) $< -o $@

build/queue: tests/receiver_queue.cpp
	@mkdir -p build
	$(CXX) $(TOOLCHAIN) $(CXXFLAGS) -I tests/fakes $< -o $@

clean:
	rm -rf build

.PHONY: test clean