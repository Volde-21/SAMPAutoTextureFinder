#pragma once
#include <windows.h>
#include <d3d9.h>

namespace satf {

struct D3D9Callbacks
{
    void (*onEndScene)(IDirect3DDevice9* device)                                         = nullptr;
    void (*onPreReset)(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)              = nullptr;
    void (*onPostReset)(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params, HRESULT hr) = nullptr;
};

// Hook IDirect3DDevice9::EndScene (index 42) dan ::Reset (index 16) via Kiero + MinHook.
class D3D9Hook
{
public:
    static bool Install(const D3D9Callbacks& callbacks);
    static void Uninstall();
    static bool IsInstalled();
};

} // namespace satf
