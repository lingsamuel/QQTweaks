# WSL 下使用 MinGW-w64 生成 Windows x86 原生实验程序和兼容 DLL。
CXX := i686-w64-mingw32-g++
CC := i686-w64-mingw32-gcc
MINHOOK ?= $(HOME)/RefProjects/minhook-v1.3.4
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wno-cast-function-type -static -s
export TMPDIR := $(CURDIR)/build

MINHOOK_OBJS := build/hook.o build/buffer.o build/trampoline.o build/hde/hde32.o
IMAGE_SRCS := src/webp.cpp src/replacement.cpp src/replacement.S src/rich_picture.cpp src/png_paste.cpp
SCROLL_SRCS := src/scroll.cpp src/scroll.S

.PHONY: all
all: build/image-probe.exe build/QQTweaks.dll build/version.dll

build/image-probe.exe: tests/image-probe.cpp tests/replacement.h tests/scroll.h | build
	$(CXX) $(CXXFLAGS) -municode $< -o $@ -lole32 -loleaut32 -lgdi32

build/%.o: $(MINHOOK)/src/%.c | build
	$(CC) -O2 -c $< -o $@

build/QQTweaks.dll: src/install.cpp $(IMAGE_SRCS) $(SCROLL_SRCS) src/images.h $(MINHOOK_OBJS)
	$(CXX) $(CXXFLAGS) -shared -mstackrealign -I$(MINHOOK)/include $(filter %.cpp %.S %.o,$^) -o $@ -lole32 -lwindowscodecs -luuid -lgdi32
	cp $(MINHOOK)/LICENSE.txt build/MinHook-LICENSE.txt

build/version.dll: src/install.cpp src/version_proxy.cpp src/version_proxy.S src/version.def $(IMAGE_SRCS) $(SCROLL_SRCS) src/images.h $(MINHOOK_OBJS)
	$(CXX) $(CXXFLAGS) -DQQTWEAKS_PROXY -shared -mstackrealign -I$(MINHOOK)/include $(filter %.cpp %.S %.def %.o,$^) -o $@ -lole32 -lwindowscodecs -luuid -lgdi32
	cp $(MINHOOK)/LICENSE.txt build/MinHook-LICENSE.txt

build:
	mkdir -p build

build/hde/hde32.o: | build/hde
build/hde:
	mkdir -p $@
