#pragma once
#include <cstdint>

// Alamat memori GTA San Andreas 1.0 US (gta_sa.exe, unpacked/compact).
namespace satf::game {

// Deteksi versi: DWORD 0x94BF di alamat ini = 1.0 US, di alamat EU = 1.0 EU.
constexpr uintptr_t kVersionCheckUS = 0x82457C;
constexpr uintptr_t kVersionCheckEU = 0x8245BC;
constexpr uint32_t  kVersionMagic   = 0x94BF;

// IDirect3DDevice9* milik RenderWare (RwD3D9Device).
constexpr uintptr_t kRwD3D9Device = 0xC97C28;

// RsGlobal.ps -> psGlobalType*, field pertama = HWND window.
constexpr uintptr_t kRsGlobalPs = 0xC17054;

// Kunci kamera mouse:
//  0x53F417 : call CPad::getMouseState         -> NOP x5
//  0x53F41F : test eax,eax ; jl rel32          -> xor eax,eax ; jz rel32 (selalu lompat)
//  0x6194A0 : RsMouseSetPos                    -> ret (kursor tidak di-recenter)
constexpr uintptr_t kCPadGetMouseStateCall = 0x53F417;
constexpr uintptr_t kCPadMouseStateTest    = 0x53F41F;
constexpr uintptr_t kRsMouseSetPos         = 0x6194A0;

} // namespace satf::game
