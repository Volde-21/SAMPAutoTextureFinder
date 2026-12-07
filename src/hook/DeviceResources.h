#pragma once
#include <windows.h>
#include <d3d9.h>

namespace satf {

// Resource D3D9 (D3DPOOL_DEFAULT) yang wajib dilepas sebelum IDirect3DDevice9::Reset
// dan dibuat ulang sesudahnya (Alt-Tab, ganti resolusi). Dipakai Texture Atlas di TAHAP 3.
class IDeviceResource
{
public:
    virtual ~IDeviceResource() = default;
    virtual void OnDeviceLost() = 0;
    virtual void OnDeviceReset(IDirect3DDevice9* device) = 0;
};

class DeviceResources
{
public:
    static void Register(IDeviceResource* resource);
    static void Unregister(IDeviceResource* resource);

    // Dipanggil oleh hook Reset (thread render).
    static void NotifyLost();
    static void NotifyReset(IDirect3DDevice9* device);

    // True di antara NotifyLost() dan NotifyReset() yang sukses.
    static bool IsDeviceLost();
};

} // namespace satf
