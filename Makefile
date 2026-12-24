# WSL 下使用 MinGW-w64 生成 Windows x86 原生实验程序和兼容 DLL。
CXX := i686-w64-mingw32-g++
CC := i686-w64-mingw32-gcc
MINHOOK ?= $(HOME)/RefProjects/minhook-v1.3.4
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wno-cast-function-type -static -s
export TMPDIR := $(CURDIR)/build

MINHOOK_OBJS := build/hook.o build/buffer.o build/trampoline.o build/hde/hde32.o
IMAGE_SRCS := src/webp.cpp src/replacement.cpp src/replacement.S src/rich_picture.cpp src/png_paste.cpp
SCROLL_SRCS := src/scroll.cpp src/scroll.S
ARK_SRCS := src/ark_frame.cpp src/ark_fields.cpp src/ark_cover.cpp src/ark_draw.cpp src/struct_share.cpp
TWEAK_SRCS := src/install.cpp src/chat_links.cpp $(ARK_SRCS) $(IMAGE_SRCS) $(SCROLL_SRCS)
TWEAK_LIBS := -lole32 -loleaut32 -lwindowscodecs -luuid -lgdi32 -lshell32 -lwininet

.PHONY: all
all: build/image-probe.exe build/QQTweaks.dll build/version.dll

build/image-probe.exe: tests/image-probe.cpp tests/replacement.h tests/scroll.h tests/chat_links.h tests/ark_share.h tests/struct_share.h $(MINHOOK_OBJS) | build
	$(CXX) $(CXXFLAGS) -municode -I$(MINHOOK)/include $< $(MINHOOK_OBJS) -o $@ -lole32 -loleaut32 -lgdi32

build/%.o: $(MINHOOK)/src/%.c | build
	$(CC) -O2 -c $< -o $@

build/QQTweaks.dll: $(TWEAK_SRCS) src/images.h src/ark_share.h $(MINHOOK_OBJS)
	$(CXX) $(CXXFLAGS) -shared -mstackrealign -I$(MINHOOK)/include $(filter %.cpp %.S %.o,$^) -o $@ $(TWEAK_LIBS)
	cp $(MINHOOK)/LICENSE.txt build/MinHook-LICENSE.txt

build/version.dll: src/version_proxy.cpp src/version_proxy.S src/version.def $(TWEAK_SRCS) src/images.h src/ark_share.h $(MINHOOK_OBJS)
	$(CXX) $(CXXFLAGS) -DQQTWEAKS_PROXY -shared -mstackrealign -I$(MINHOOK)/include $(filter %.cpp %.S %.def %.o,$^) -o $@ $(TWEAK_LIBS)
	cp $(MINHOOK)/LICENSE.txt build/MinHook-LICENSE.txt

build:
	mkdir -p build

build/hde/hde32.o: | build/hde
build/hde:
	mkdir -p $@
