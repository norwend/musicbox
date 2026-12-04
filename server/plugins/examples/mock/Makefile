# Сборка mock-аддона (GCC ≥ 15, C++23-модули).
# SDK (mb.plugin + mb.kit) и тест-харнесс берутся из ../sdk.
#
# `import std;` обеспечивается модулем std, собранным из исходников libstdc++
# (bits/std.cc — поставляется вместе с GCC); CMake ≥ 4 при сборке с GCC 16
# делает это автоматически — тут явное правило для наглядности.

CXX ?= g++
CXXFLAGS ?= -std=c++23 -fmodules -O2 -Wall -Wextra
BUILD := build
SDK_DIR := ../../sdk

STDCXX_DIR := $(shell LC_ALL=C echo | $(CXX) -x c++ -E -v - 2>&1 | sed -n 's|^ \(.*include/c++/[0-9.]*\)/$$|\1|p' | head -1)
STD_CC := $(STDCXX_DIR)/bits/std.cc

.DEFAULT_GOAL := all

all: $(BUILD)/libmock_addon.so $(BUILD)/mb_host_demo $(BUILD)/mb_harness

$(BUILD)/std.o: | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -w -fsearch-include-path -c $(STD_CC) -o $@

$(BUILD)/mb.plugin.o: $(SDK_DIR)/mb.plugin.cppm | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mb.kit.o: $(SDK_DIR)/mb.kit.cppm $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mock_addon.o: src/mock_addon.cpp $(BUILD)/mb.kit.o
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(BUILD)/libmock_addon.so: $(BUILD)/mock_addon.o $(BUILD)/mb.kit.o $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) -shared $^ -o $@

$(BUILD)/mb_host_demo: host/mb_host_demo.cpp $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) $< $(BUILD)/mb.plugin.o $(BUILD)/std.o -ldl -o $@

$(BUILD)/mb_harness: $(SDK_DIR)/host/mb_harness.cpp $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) $< $(BUILD)/mb.plugin.o $(BUILD)/std.o -ldl -o $@

run: $(BUILD)/libmock_addon.so $(BUILD)/mb_host_demo
	./$(BUILD)/mb_host_demo $(BUILD)/libmock_addon.so

test: $(BUILD)/libmock_addon.so $(BUILD)/mb_harness
	./$(BUILD)/mb_harness $(BUILD)/libmock_addon.so tests.txt

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) gcm.cache

.PHONY: all run test clean
