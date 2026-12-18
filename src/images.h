#pragma once
#include <windows.h>
#include <MinHook.h>

// 私有接口只在对应的 QQ x86 模块上核实过。
static_assert(sizeof(void *) == 4);
bool prepareWebP(HMODULE ark, HMODULE ximage);
bool prepareReplacement(HMODULE af);
