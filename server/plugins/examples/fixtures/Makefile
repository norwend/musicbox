# Сборка example-аддона fixtures (GCC ≥ 15, C++23-модули).
CXX ?= g++
CXXFLAGS ?= -std=c++23 -fmodules -O2 -Wall -Wextra
BUILD := build
SDK_DIR := ../../sdk

STDCXX_DIR := $(shell LC_ALL=C echo | $(CXX) -x c++ -E -v - 2>&1 | sed -n 's|^ \(.*include/c++/[0-9.]*\)/$$|\1|p' | head -1)
STD_CC := $(STDCXX_DIR)/bits/std.cc

.DEFAULT_GOAL := all
all: $(BUILD)/libfixtures_addon.so

$(BUILD)/std.o: | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -w -fsearch-include-path -c $(STD_CC) -o $@

$(BUILD)/mb.plugin.o: $(SDK_DIR)/mb.plugin.cppm | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mb.kit.o: $(SDK_DIR)/mb.kit.cppm $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/fixtures_addon.o: src/fixtures_addon.cpp $(BUILD)/mb.kit.o
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(BUILD)/libfixtures_addon.so: $(BUILD)/fixtures_addon.o $(BUILD)/mb.kit.o $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) -shared $^ -o $@

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) gcm.cache

.PHONY: all clean
