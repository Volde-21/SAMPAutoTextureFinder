#include "hook/DeviceResources.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace satf {

namespace {
std::mutex                    g_mutex;
std::vector<IDeviceResource*> g_resources;
std::atomic<bool>             g_lost{false};

std::vector<IDeviceResource*> CopyList()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_resources;
}
} // namespace

void DeviceResources::Register(IDeviceResource* resource)
{
    if (resource == nullptr)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (std::find(g_resources.begin(), g_resources.end(), resource) == g_resources.end())
        g_resources.push_back(resource);
}

void DeviceResources::Unregister(IDeviceResource* resource)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_resources.erase(std::remove(g_resources.begin(), g_resources.end(), resource), g_resources.end());
}

void DeviceResources::NotifyLost()
{
    g_lost.store(true);
    for (IDeviceResource* resource : CopyList())
        resource->OnDeviceLost();
}

void DeviceResources::NotifyReset(IDirect3DDevice9* device)
{
    for (IDeviceResource* resource : CopyList())
        resource->OnDeviceReset(device);
    g_lost.store(false);
}

bool DeviceResources::IsDeviceLost()
{
    return g_lost.load();
}

} // namespace satf
