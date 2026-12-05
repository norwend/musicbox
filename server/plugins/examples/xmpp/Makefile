# Сборка example-аддона xmpp (GCC >= 15, C++23-модули).
CXX ?= g++
CXXFLAGS ?= -std=c++23 -fmodules -O2 -Wall -Wextra
BUILD := build
SDK_DIR := ../../sdk
NAME := xmpp
PKG_CONFIG ?= pkg-config
NLOHMANN_CFLAGS := $(shell $(PKG_CONFIG) --cflags nlohmann_json 2>/dev/null)
TEST_BIN := $(BUILD)/test_xmpp_transport

STDCXX_DIR := $(shell LC_ALL=C echo | $(CXX) -x c++ -E -v - 2>&1 | sed -n 's|^ \(.*include/c++/[0-9.]*\)/$$|\1|p' | head -1)
STD_CC := $(STDCXX_DIR)/bits/std.cc

.DEFAULT_GOAL := all
all: $(BUILD)/lib$(NAME)_addon.so

$(BUILD)/std.o: | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -w -fsearch-include-path -c $(STD_CC) -o $@

$(BUILD)/mb.plugin.o: $(SDK_DIR)/mb.plugin.cppm | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/mb.kit.o: $(SDK_DIR)/mb.kit.cppm $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) $(CXXFLAGS) -fPIC -x c++ $< -c -o $@

$(BUILD)/$(NAME)_addon.o: src/$(NAME)_addon.cpp $(BUILD)/mb.kit.o
	$(CXX) $(CXXFLAGS) $(NLOHMANN_CFLAGS) -fPIC -c $< -o $@

$(BUILD)/lib$(NAME)_addon.so: $(BUILD)/$(NAME)_addon.o $(BUILD)/mb.kit.o $(BUILD)/mb.plugin.o $(BUILD)/std.o
	$(CXX) -shared $^ -o $@

# Самотест транспорта: mock-XMPP на localhost + собранный .so (dlopen).
$(BUILD)/test_xmpp_transport.o: test/test_xmpp_transport.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -pthread -c $< -o $@

$(TEST_BIN): $(BUILD)/test_xmpp_transport.o $(BUILD)/lib$(NAME)_addon.so
	$(CXX) $(BUILD)/test_xmpp_transport.o -pthread -ldl -o $@

test: $(TEST_BIN)
	./$(TEST_BIN) $(BUILD)/lib$(NAME)_addon.so

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) gcm.cache

.PHONY: all clean test
