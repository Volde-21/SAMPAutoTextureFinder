#include "core/Plugin.h"

#include <windows.h>

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(module);
        satf::Plugin::Start(module);
        break;

    case DLL_PROCESS_DETACH:
        // reserved != nullptr -> proses sedang berakhir (game ditutup).
        satf::Plugin::Stop(reserved != nullptr);
        break;

    default:
        break;
    }
    return TRUE;
}
