#include "core/mod.h"

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include <tlhelp32.h>
#include <winver.h>
#include <cwctype>

#include "core/log.h"
#include "core/paths.h"
#include "game/broomblend.h"
#include "game/broomclips.h"
#include "game/broomchart.h"
#include "game/analogspeed.h"
#include "game/broomrows.h"
#include "game/broomy.h"
#include "game/callgate.h"
#include "game/captivepatches.h"
#include "game/damianeclips.h"
#include "game/equipfix.h"
#include "game/farhook.h"
#include "game/gamefile.h"
#include "game/grant.h"
#include "game/leanblend.h"
#include "game/mem.h"
#include "game/aimrate.h"
#include "game/riderfix.h"
#include "game/sidesaddleclips.h"
#include "ini_default.h"
#include "integrations/cmm/cmm_integration.h"
#include "version.h"

namespace
{
    std::atomic<bool> g_stop{false};
    HANDLE g_thread = nullptr;

    // The game is not the only process that loads this plugin.
    // crashpad_handler.exe does too, with a 671,744-byte image.
    constexpr size_t kMinGameImage = 64ull * 1024 * 1024;

    bool IsGame() { return bm::mem::Game().base && bm::mem::Game().size >= kMinGameImage; }

    HMODULE g_module = nullptr;

    // The exe's file version, as its version resource has it, so a report
    // says which build it came from.
    std::string ExeVersion()
    {
        wchar_t path[MAX_PATH] = {};
        if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return "unknown";
        DWORD ignored = 0;
        const DWORD bytes = GetFileVersionInfoSizeW(path, &ignored);
        if (!bytes) return "with no version resource";
        std::vector<uint8_t> buf(bytes);
        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT ffiBytes = 0;
        if (!GetFileVersionInfoW(path, 0, bytes, buf.data()) ||
            !VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&ffi), &ffiBytes) || !ffi ||
            ffi->dwSignature != 0xFEEF04BD)
            return "unknown";
        char v[48];
        snprintf(v, sizeof v, "%u.%u.%u.%u", HIWORD(ffi->dwFileVersionMS), LOWORD(ffi->dwFileVersionMS),
                 HIWORD(ffi->dwFileVersionLS), LOWORD(ffi->dwFileVersionLS));
        return v;
    }

    // Every other loaded module with "broom" in its name: a second copy of
    // Broomy (a DMM install and a manual one, or an old BroomMount.asi) hooks
    // the same reads twice. Bug 1146059 asked which of the ways Broomy can be
    // missing a player has, and this is one the log could not tell.
    void LogOtherCopies()
    {
        wchar_t own[MAX_PATH] = {};
        GetModuleFileNameW(g_module, own, MAX_PATH);
        LOG("[mod] this plugin is %ls.", own);
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap == INVALID_HANDLE_VALUE)
        {
            LOG("[mod] the loaded modules could not be listed (error %lu), so a second copy of Broomy would go unseen.",
                GetLastError());
            return;
        }
        MODULEENTRY32W me{ sizeof me };
        int others = 0;
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
        {
            if (me.hModule == g_module) continue;
            std::wstring lower(me.szModule);
            for (wchar_t& c : lower) c = towlower(c);
            if (lower.find(L"broom") == std::wstring::npos) continue;
            ++others;
            LOG_ERR("[mod] a second copy of Broomy is loaded: %ls. Two copies serve the same tables and hook the same "
                    "functions; keep one (a manual install in bin64 or the DMM one, not both).", me.szExePath);
        }
        CloseHandle(snap);
        if (!others) LOG("[mod] no other copy of Broomy is loaded.");
    }

    int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    int ReadSetting(const wchar_t* key, int fallback)
    {
        return static_cast<int>(GetPrivateProfileIntW(L"settings", key, fallback, bm::Paths::File(BM_INI).c_str()));
    }

    // A DMM install is the plugin on its own, so there is no ini beside it.
    // Write the documented one out when there is none. An existing file is
    // never touched.
    void WriteDefaultIni()
    {
        const std::wstring path = bm::Paths::File(BM_INI);
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f)
        {
            LOG("[ini] %ls could not be written; every default is compiled in, so the plugin still runs.", BM_INI);
            return;
        }
        const bool ok = fwrite(kDefaultIni, 1, kDefaultIniSize, f) == kDefaultIniSize;
        fclose(f);
        LOG(ok ? "[ini] no %ls beside the plugin, so one was written with every setting at its default."
               : "[ini] %ls was created but not written in full. Delete it and it will be written again.", BM_INI);
    }

    bool g_serving = false;

    // Broomy's riding blend (broomblend.h): the broom's own clips, laid out
    // for Broomy's speeds so its nose pitches with the angle it flies at.
    // Every blend path in Broomy's charts names this file. Kliff's
    // broom_rider_move gets the same layout with rings of its own, so his
    // lean follows Broomy's speed.
    const std::string g_blend(reinterpret_cast<const char*>(bm::broomchart::kBroomBlendBytes),
                              sizeof bm::broomchart::kBroomBlendBytes);
    const std::string g_riderBlend(reinterpret_cast<const char*>(bm::broomchart::kRiderBlendBytes),
                                   sizeof bm::broomchart::kRiderBlendBytes);
    constexpr char kBlendLeaf[] = "/broom_riding_move.motionblending";
    constexpr char kRiderBlendLeaf[] = "/broom_rider_move.motionblending";

    // Damiane's copy of Kliff's lean blend, which her nodes in his riding
    // charts name (damianepatches.h): his rings, her clips (damianeclips.h)
    // and her skeleton, phw_01, as the game's own phw_ blends name it. No
    // pack holds it, so find and exists see his in its place.
    constexpr char kHerBlend[] = "character/binary/motionblending/phw_locomotion/phw_broom_rider_move.motionblending";
    constexpr char kHisBlend[] = "character/binary/motionblending/phm/broom_rider_move.motionblending";
    constexpr char kHisClips[] = "1_pc/1_phm/00_riding/cd_phm_rd_broom", kHerClips[] = "1_pc/2_phw/00_riding/cd_phw_rd_broom";
    constexpr char kHisSkeleton[] = "character/model/1_pc/1_phm/phm_01.pab",
                   kHerSkeleton[] = "character/model/1_pc/2_phw/phw_01.pab";
    static_assert(sizeof kHisClips == sizeof kHerClips && sizeof kHisSkeleton == sizeof kHerSkeleton,
                  "a name in the blend keeps its length");

    std::string Renamed(std::string bytes, const char* from, const char* to)
    {
        for (size_t at = bytes.find(from); at != std::string::npos; at = bytes.find(from, at))
            bytes.replace(at, strlen(to), to);
        return bytes;
    }

    const std::string g_herBlend = Renamed(Renamed(g_riderBlend, kHisClips, kHerClips), kHisSkeleton, kHerSkeleton);

    // The clips Broomy carries: the broom's level takeoff and hover idle,
    // Kliff's push-off and leans, every broom clip with its cargo seat behind
    // Kliff (broomclips.h), Damiane's (damianeclips.h), and a bounty lying
    // across the broom (captivepatches.h).
    // A clip no pack holds has a stand-in, a shipped file find and exists see
    // in its place; the hover replaces the idle.
    // With SideSaddle=1 the side-saddle clips (sidesaddleclips.h) come first,
    // so they go in for the astride ones of the same path: Kliff's idle,
    // push-off, leans, climb and dive, and Damiane's. Oongka plays Kliff's.
    struct Carried
    {
        const bm::broomchart::BroomClip* clip;
        std::string bytes;
        bool side;
    };
    std::vector<Carried> g_clips;
    bool g_sideSaddle = false;
    // The load row stays on in a release. A test build that sets this false
    // takes Broom_Carry_Dead off Broomy's row and the cargo seat off its
    // vehicle row, which is how the 26 November tests told whether the load
    // row took the d-pad radials. No ini key reads it, so the shipped ini
    // describes every key the plugin reads.
    bool g_loadRow = true;

    // Before SupplyLoads, so Supply never sees the list change.
    void CarryClips(bool side)
    {
        auto add = [](const bm::broomchart::BroomClip& c, bool s) {
            g_clips.push_back({ &c, std::string(reinterpret_cast<const char*>(c.data), c.size), s });
        };
        if (side)
            for (const bm::broomchart::BroomClip& c : bm::sidesaddle::kClips) add(c, true);
        for (const bm::broomchart::BroomClip& c : bm::broomchart::kBroomClips) add(c, false);
        for (const bm::broomchart::BroomClip& c : bm::damiane::kClips) add(c, false);
        for (const bm::broomchart::BroomClip& c : bm::captive::kClips) add(c, false);
    }

    bool EndsWithI(const char* path, size_t n, const char* tail)
    {
        const size_t t = strlen(tail);
        return n >= t && _stricmp(path + n - t, tail) == 0;
    }

    // Called on every async load, Read, find and existence check.
    const std::string* Supply(const char* path, std::string* standIn)
    {
        const size_t n = strlen(path);
        if (EndsWithI(path, n, kHerBlend))
        {
            if (standIn) *standIn = kHisBlend;
            static volatile LONG logged = 0;
            if (!standIn && InterlockedIncrement(&logged) <= 4) LOG("[blend] Damiane's lean blend goes in for %s.", path);
            return &g_herBlend;
        }
        const bool rider = EndsWithI(path, n, kRiderBlendLeaf);
        if (rider || EndsWithI(path, n, kBlendLeaf))
        {
            static volatile LONG logged = 0;
            if (InterlockedIncrement(&logged) <= 8)
                LOG("[blend] %s goes in for %s.", rider ? "Kliff's lean blend" : "Broomy's riding blend", path);
            return rider ? &g_riderBlend : &g_blend;
        }
        for (const Carried& k : g_clips)
        {
            const bm::broomchart::BroomClip& c = *k.clip;
            if (!EndsWithI(path, n, c.path)) continue;
            if (standIn && c.standIn) *standIn = c.standIn;
            if (k.side)
            {
                // Every load, so a play test shows each one that went in.
                if (!standIn) LOG("[saddle] side-saddle %s goes in for %s.", strrchr(c.path, '/') + 1, path);
                return &k.bytes;
            }
            static volatile LONG logged = 0;
            if (!standIn && InterlockedIncrement(&logged) <= 60)
                LOG("[clips] Broomy's own %s goes in for %s.", strrchr(c.path, '/') + 1, path);
            return &k.bytes;
        }
        return nullptr;
    }

    DWORD WINAPI Worker(LPVOID)
    {
        WriteDefaultIni();
        const bool give = ReadSetting(L"GiveBroomy", 1) != 0;
        LOG("[mod] %s %s, running on Crimson Desert exe %s. GiveBroomy=%d", BM_NAME, BM_VERSION, ExeVersion().c_str(),
            give ? 1 : 0);
        LogOtherCopies();
        if (!g_serving)
            LOG_ERR("[mod] Broomy's files are not being served (see the [files] line above), so Broomy does not exist "
                    "this session.");
        const bool granting = g_serving && bm::grant::Install(give);
        if (g_serving) bm::callgate::Install();
        if (g_serving) bm::equipfix::Install();
        if (g_serving) bm::leanblend::Install();
        bm::analogspeed::SetSlowest(ReadSetting(L"SlowestPush", 15));
        if (g_serving) bm::analogspeed::Install();
        if (g_serving && !give) LOG("[grant] GiveBroomy=0, so no save is given Broomy.");
        if (g_serving && g_sideSaddle)
            LOG("[saddle] SideSaddle=1, so Kliff, Damiane and Oongka ride side-saddle, both legs over Broomy's left "
                "side: %zu side-saddle clips go in for the astride ones, each foot on the astride ankle under its "
                "shin and the neck and head turned from the astride ones on every frame. Getting on and off stays "
                "astride.",
                _countof(bm::sidesaddle::kClips));
        else if (g_serving)
            LOG("[saddle] SideSaddle=0, so riders sit astride.");
        if (g_serving)
            LOG("[tables] LoadRow=%d, so Broomy's row %s Broom_Carry_Dead and its vehicle row %s the cargo seat.",
                g_loadRow ? 1 : 0, g_loadRow ? "lists" : "does not list", g_loadRow ? "has" : "does not have");
        int ticks = 0;
        while (!g_stop.load())
        {
            Sleep(500);
            if (granting) bm::grant::Tick();
            // Once, 30 seconds in, so the memory checks from loading have run.
            if (++ticks == 60)
                LOG("[mem] the region cache lock is a static SRWLOCK, taken %ld times so far.",
                    bm::mem::RegionLockCount());
        }
        return 0;
    }
}

namespace bm::Mod
{
    void EarlyInstall(HMODULE module)
    {
        g_module = module;
        // On the loading thread, before the game's own start-up code runs,
        // so the files it reads at boot are seen too.
        Paths::Init(module);
        if (!IsGame()) return;
        bm::broomchart::Speeds speeds;
        speeds.ground = Clamp(ReadSetting(L"GroundSpeed", speeds.ground), 10, 1000);
        speeds.flight = Clamp(ReadSetting(L"FlightSpeed", speeds.flight), 10, 1000);
        speeds.boost = Clamp(ReadSetting(L"BoostSpeed", speeds.boost), 100, 500);
        speeds.climb = Clamp(ReadSetting(L"ClimbSpeed", speeds.climb), 10, 1000);
        speeds.braking = Clamp(ReadSetting(L"Braking", speeds.braking), 100, 5000);
        speeds.turn = Clamp(ReadSetting(L"TurnSpeed", speeds.turn), 50, 500);
        bm::broomchart::SetSpeeds(speeds);
        g_sideSaddle = ReadSetting(L"SideSaddle", 0) != 0;
        CarryClips(g_sideSaddle);
        bm::broomrows::OfferLoad(g_loadRow);
        g_serving = bm::broomy::Install(bm::broomy::kChartsPadded);
        if (g_serving) bm::gamefile::SupplyLoads(&Supply);
        if (g_serving) bm::riderfix::Install(false);
        if (g_serving) bm::aimrate::Install();
    }

    void Initialize(HMODULE module)
    {
        g_module = module;
        Paths::Init(module);
        if (!IsGame())
        {
            wchar_t name[96];
            _snwprintf_s(name, _countof(name), _TRUNCATE, L"%s.other", BM_FILEBASE);
            Log::ClaimSingle(name);
            wchar_t exe[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const wchar_t* leaf = wcsrchr(exe, L'\\');
            LOG("[mod] %ls (pid %lu) is not the game, so nothing is done here. The game's own log is %ls.log.",
                leaf ? leaf + 1 : exe, GetCurrentProcessId(), BM_FILEBASE);
            Log::Shutdown();
            return;
        }
        Log::Claim(BM_FILEBASE);
        g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        //CMM integration: detects CrimsonModMenu.asi at runtime and registers settings; does nothing when the host is absent.
        bm::cmm::Initialize();
    }

    void Shutdown(bool processExiting)
    {
        bm::cmm::Shutdown(processExiting);
        g_stop.store(true);
        if (processExiting)
        {
            Log::Shutdown();
            return;
        }
        bm::analogspeed::Stop();
        if (g_thread)
        {
            WaitForSingleObject(g_thread, 3000);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        farhook::RemoveAll();
        Log::Shutdown();
    }
}
