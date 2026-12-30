#pragma once

#include <mutex>
#include <string>

extern std::recursive_mutex g_imguiMutex;

void EspOverlayLog(const std::wstring &text);
bool D3D12OverlayIsActive();
bool NativeMenuIsVisible();
void DrawEspOverlayImGui();
void DrawEspSkillDetailsImGui();
unsigned long long D3D12OverlayCreateTextureSrv(void *nativeTexture);
