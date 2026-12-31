#pragma once

//Public interface of the Crimson Mod Menu integration, implemented in cmm_integration.cpp.
//When the host CrimsonModMenu.asi is absent or the handshake fails, the mod keeps
//running standalone.
namespace bm::cmm
{
    //Call at the end of bm::Mod::Initialize, on the game process main thread, outside the loader lock.
    //Only lightweight init here: read the INI and start background threads.
    //Host detection and registration run on a background thread, so mod startup is never
    //blocked and a host that loads after this mod is still found.
    void Initialize();

    //Unregisters the mod and stops the integration threads; can be called from
    //bm::Mod::Shutdown.
    //Stop new save requests and connect retries first, then call unregister_mod,
    //always outside any callback.
    void Shutdown(bool processExiting = false);

    //Whether the host was found and registration succeeded.
    bool Registered();
}
