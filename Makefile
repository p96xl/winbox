# Builds winbox itself, and into build/ the parts it uses.
CXXFLAGS ?= -O2 -Wall -Wextra -Wno-missing-field-initializers
CXX20 = $(CXX) -std=c++20 $(CXXFLAGS)
PKG = pkg-config
CORE = $(addprefix build/,core.o sandbox.o menu.o browser.o report.o parts.o engine.o)
HEADERS = $(wildcard src/*.hpp)

all: winbox build/inside build/steady.so build/icon build/winbox-gui

build/%.o: src/%.cpp $(HEADERS) | build
	$(CXX20) $(if $(filter windows,$*),$(shell $(PKG) --cflags x11 xext xres)) -c -o $@ $<
winbox: $(CORE) build/main.o build/setup.o build/windows.o
	$(CXX) -s -o $@ $^ $(shell $(PKG) --libs x11 xext xres) -pthread
build/winbox-gui: src/gui.cpp $(CORE) $(HEADERS)
	$(CXX20) $(shell $(PKG) --cflags gtk+-3.0) -s -o $@ $< $(CORE) $(shell $(PKG) --libs gtk+-3.0) -pthread
build/test-gui: tests/test_gui.cpp src/gui.cpp $(CORE) $(HEADERS)
	$(CXX20) $(shell $(PKG) --cflags gtk+-3.0) -o $@ $< $(CORE) $(shell $(PKG) --libs gtk+-3.0) -pthread
# Static, because it runs inside other systems' containers.
build/inside: src/inside.cpp src/json.hpp | build
	$(CXX20) -static -s -o $@ $<
build/steady.so: src/steady.c | build
	$(CC) -shared -fPIC -O2 -s -o $@ $<
build/icon: src/icon.cpp | build
	$(CXX20) $(shell $(PKG) --cflags libpng) -s -o $@ $< $(shell $(PKG) --libs libpng)
build:
	mkdir -p build
clean:
	rm -rf build winbox
.PHONY: all clean
