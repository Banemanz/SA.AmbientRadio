#define NOMINMAX
#include "InstallPaths.h"
extern "C" void WINAPI QueueRadioBootstrap(HMODULE);
BOOL WINAPI DllMain(HINSTANCE m,DWORD reason,LPVOID){
    if(reason==DLL_PROCESS_ATTACH){
        // Standard MSVC CRT entry. Create the user configuration directly,
        // just like III, before any audio or game integration is attempted.
        sa_radio::PrepareInstallPaths(m);
        QueueRadioBootstrap(m);
    }
    return TRUE;
}
