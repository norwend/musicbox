# Сборка mock-аддона (GCC ≥ 15, C++23-модули)
#
# `import std;` обеспечивается модулем std, собранным из исходников libstdc++
# (bits/std.cc — поставляется вместе с GCC); CMake ≥ 4 при сборке с GCC 16
# делает это автоматически — тут явное правило для наглядности.

CXX ?= g++
CXXFLAGS ?= -std=c++23 -fmodules -O2 -Wall -Wextra
BUILD := build

.DEFAULT_GOAL := all

all: $(BUILD)/libmock_addon.so $(BUILD)/mb_host_demo

# Каталог C++-заголовков GCC (локаленезависимо) и исходник модуля std:
STDCXX_DIR := $(shell LC_ALL=C echo | $(CXX) -x c++ -E -v - 2>&1 | sed -n 's|^ \(.*include/c++/[0-9.]*\)/$$|\1|p' | head -1)
STD_CC := $(STDCXX_DIR)/bits/std.cc

$(BUILD)/std.o: | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -w -fsearch-include-path -c $(STD_CC) -o $@

$(BUILD)/mb.plugin.o: include/mb.plugin.cppm | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mock_addon.o: src/mock_addon.cpp $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(BUILD)/libmock_addon.so: $(BUILD)/mock_addon.o $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) -shared $^ -o $@

$(BUILD)/mb_host_demo: host/mb_host_demo.cpp $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) $< $(BUILD)/mb.plugin.o $(BUILD)/std.o -ldl -o $@

run: $(BUILD)/libmock_addon.so $(BUILD)/mb_host_demo
	./$(BUILD)/mb_host_demo $(BUILD)/libmock_addon.so

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) gcm.cache

.PHONY: run clean
