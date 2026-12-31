#include "integrations/cmm/cmm_integration.h"

//Runtime detection of CrimsonModMenu.asi determines whether the mod registers with the menu.
//When the host is not detected the mod keeps running standalone.

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include <crimson_mod_menu_api.h>
//C++ SDK header: provides the crimson::v1::LoadApi negotiation and the
//crimson::Value construction helpers.
#include <crimson_mod_menu.hpp>

#include "core/log.h"
#include "core/paths.h"
#include "version.h"

namespace bm::cmm
{
namespace
{
    //Setting table mirroring the [settings] section of Broomy.ini.
    //Keys and defaults match the ReadSetting calls in mod.cpp.
    //Ranges match the ;@ directives in Broomy.ini and the Clamp calls in EarlyInstall.
    struct SettingDef
    {
        const char*    key;
        const wchar_t* wkey;
        bool           isBool;
        int            defaultValue;
        int            minValue;
        int            maxValue;
        const char*    title;
        const char*    description;
    };

    //Every key is read at startup, each marked Read at startup in Broomy.ini.
    //So every item carries the requires_restart flag and the host prompts a restart after saving.
    //Menu edits are written back to Broomy.ini and applied by the mod itself on the next launch.
    const SettingDef kSettings[] =
    {
        { "GiveBroomy",  L"GiveBroomy",  true,  1,    0,    1,    "Give Broomy",
          "Give Broomy to a save that does not have it yet." },
        { "GroundSpeed", L"GroundSpeed", false, 250,  10,   1000, "Ground speed (% of the Wyvern's)",
          "Broomy's speed on the ground, in percent of the Wyvern's." },
        { "FlightSpeed", L"FlightSpeed", false, 250,  10,   1000, "Flight speed (% of the Wyvern's)",
          "Broomy's speed in the air, in percent of the Wyvern's." },
        { "BoostSpeed",  L"BoostSpeed",  false, 200,  100,  500,  "Boost speed (% of flight speed)",
          "The boost, which is the run key in the air, in percent of Broomy's flight speed." },
        { "ClimbSpeed",  L"ClimbSpeed",  false, 200,  10,   1000, "Climb speed (% of the Wyvern's)",
          "How fast Broomy climbs and dives, in percent of the Wyvern's." },
        { "Braking",     L"Braking",     false, 1500, 100,  5000, "Braking (% of the Wyvern's)",
          "How hard Broomy brakes once you let go of the controls, in percent of the Wyvern's." },
        { "TurnSpeed",   L"TurnSpeed",   false, 200,  50,   500,  "Turn speed (% of the Wyvern's)",
          "How fast Broomy turns, in percent of the Wyvern's." },
        { "SlowestPush", L"SlowestPush", false, 15,   5,    100,  "Speed at the lightest stick push (%)",
          "On a controller, the lightest stick push moves at this percent of the full speed." },
        { "SideSaddle",  L"SideSaddle",  true,  0,    0,    1,    "Ride side-saddle",
          "Ride side-saddle, both legs over Broomy's left side, instead of astride." },
    };
    constexpr uint32_t kSettingCount = static_cast<uint32_t>(sizeof(kSettings) / sizeof(kSettings[0]));

    constexpr char kModId[]        = "broomy";
    constexpr char kTabKey[]       = "general";
    constexpr char kTabTitle[]     = "General";
    constexpr char kSectionKey[]   = "settings";
    constexpr char kSectionTitle[] = "Settings";

    int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    //All integration state lives here.
    //Working values (being edited in the menu) stay separate from the saved snapshot
    //(the last successful disk write).
    //This gives the single-writer and Discard-restore semantics the mod owned INI pattern requires.
    struct State
    {
        std::mutex             mutex;
        int                    working[kSettingCount];
        int                    saved[kSettingCount];
        crimson::v1::ModHostSession session;
        //A save request is a complete working copy plus an auto-reset event.
        //The disk write runs on a background thread so no file I O happens inside the host
        //render thread callback.
        int                    pending[kSettingCount];
        bool                   savePending = false;
        HANDLE                 saveEvent   = nullptr;
        HANDLE                 saveThread  = nullptr;
        HANDLE                 connectThread = nullptr;
        std::atomic<bool>      stop{ false };
    };
    State g;

    //Read the whole INI at startup and clamp every value into range.
    //Missing keys fall back to the compiled-in defaults, matching how mod.cpp reads them.
    void LoadFromIni()
    {
        const std::wstring path = Paths::File(BM_INI);
        for (uint32_t i = 0; i < kSettingCount; ++i)
        {
            const SettingDef& d = kSettings[i];
            const int v = static_cast<int>(GetPrivateProfileIntW(L"settings", d.wkey, d.defaultValue, path.c_str()));
            g.working[i] = g.saved[i] = Clamp(v, d.minValue, d.maxValue);
        }
    }

    int FindSetting(const char* tabKey, const char* itemKey)
    {
        if (!tabKey || strcmp(tabKey, kTabKey) != 0 || !itemKey) return -1;
        for (uint32_t i = 0; i < kSettingCount; ++i)
            if (strcmp(itemKey, kSettings[i].key) == 0) return static_cast<int>(i);
        return -1;
    }

    //The callbacks registered with the host follow.
    //The host deep-copies all strings and structs before a callback returns.
    //So items are built in thread_local buffers with current values sampled fresh per call.

    int GetModInfo(const char*, CrimsonModInfo* out, void*)
    {
        if (!out) return 0;
        out->mod_name = "Broomy";
        out->mod_description = "A flying broom mount with a radial wedge of its own.";
        return 1;
    }

    int GetTabs(const char*, CrimsonModTabList* out, void*)
    {
        if (!out) return 0;
        static const CrimsonModTabDescriptor kTabs[] = { { kTabKey, kTabTitle } };
        out->tabs = kTabs;
        out->tab_count = 1;
        return 1;
    }

    int GetTabContent(const char* tabKey, const char*, CrimsonModTabContent* out, void*)
    {
        if (!out || !tabKey || strcmp(tabKey, kTabKey) != 0) return 0;
        try
        {
            static thread_local CrimsonModSettingItem items[kSettingCount];
            static thread_local CrimsonModSection section;
            int snapshot[kSettingCount];
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                memcpy(snapshot, g.working, sizeof snapshot);
            }
            for (uint32_t i = 0; i < kSettingCount; ++i)
            {
                const SettingDef& d = kSettings[i];
                CrimsonModSettingItem& item = items[i];
                //Build each item with the SDK control builders, then overwrite the current value.
                if (d.isBool)
                {
                    item = crimson::Toggle(d.key, d.title, d.defaultValue != 0, d.description);
                    item.current_value = crimson::Value(snapshot[i] != 0);
                }
                else
                {
                    //Every integer setting is a percentage.
                    item = crimson::IntSlider(d.key, d.title, d.defaultValue, d.minValue, d.maxValue, 1, "%d%%", d.description);
                    item.current_value = crimson::Value(snapshot[i]);
                }
                //Every key is read at startup, so saving prompts a game restart.
                item = crimson::RequiresRestart(item);
            }
            section = {};
            section.key = kSectionKey;
            section.title = kSectionTitle;
            section.items = items;
            section.item_count = kSettingCount;
            section.collapsible = 0;
            out->sections = &section;
            out->section_count = 1;
            return 1;
        }
        catch (...)
        {
            return 0;
        }
    }

    void OnSettingChanged(const char* tabKey, const char* itemKey, const CrimsonSettingValue* value, void*)
    {
        try
        {
            const int index = FindSetting(tabKey, itemKey);
            if (index < 0 || !value) return;
            const SettingDef& d = kSettings[index];
            int v = 0;
            if (d.isBool)
            {
                if (value->type != CRIMSON_VALUE_BOOL || value->bool_val > 1) return;
                v = value->bool_val ? 1 : 0;
            }
            else
            {
                if (value->type != CRIMSON_VALUE_INT) return;
                v = Clamp(value->int_val, d.minValue, d.maxValue);
            }
            //Only the working value is updated here.
            //The disk write happens on save and the effect on the next launch.
            std::lock_guard<std::mutex> lock(g.mutex);
            g.working[index] = v;
        }
        catch (...)
        {
        }
    }

    void OnResetDefaults(const char* tabKey, void*)
    {
        try
        {
            //A null tabKey means a global reset to defaults.
            //It must be handled even for tabs that were never opened.
            if (tabKey && strcmp(tabKey, kTabKey) != 0) return;
            std::lock_guard<std::mutex> lock(g.mutex);
            for (uint32_t i = 0; i < kSettingCount; ++i)
                g.working[i] = kSettings[i].defaultValue;
        }
        catch (...)
        {
        }
    }

    void OnSaveConfig(const CrimsonModConfigEntry* entries, uint32_t count, void*)
    {
        try
        {
            if (!entries && count) return;
            int complete[kSettingCount];
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                //The snapshot only covers loaded tabs, so merge it into a complete working copy first.
                //Unmapped keys keep their values.
                memcpy(complete, g.working, sizeof complete);
                for (uint32_t e = 0; e < count; ++e)
                {
                    const CrimsonModConfigEntry& entry = entries[e];
                    const int index = FindSetting(entry.tab_key, entry.item_key);
                    if (index < 0) continue;
                    const SettingDef& d = kSettings[index];
                    if (d.isBool)
                    {
                        if (entry.value.type != CRIMSON_VALUE_BOOL || entry.value.bool_val > 1) continue;
                        complete[index] = entry.value.bool_val ? 1 : 0;
                    }
                    else
                    {
                        if (entry.value.type != CRIMSON_VALUE_INT) continue;
                        complete[index] = Clamp(entry.value.int_val, d.minValue, d.maxValue);
                    }
                }
                memcpy(g.working, complete, sizeof complete);
                //Borrowed entry strings are valid only inside the callback.
                //The complete copy moves into owned storage here, then the disk write is
                //dispatched to the background thread.
                memcpy(g.pending, complete, sizeof complete);
                g.savePending = true;
            }
            if (g.saveEvent) SetEvent(g.saveEvent);
        }
        catch (...)
        {
        }
    }

    int OnDiscard(const char* const* tabKeys, uint32_t count, void*)
    {
        try
        {
            //No file I O here.
            //Only restore working values from the last successfully saved snapshot.
            for (uint32_t t = 0; t < count; ++t)
                if (!tabKeys[t] || strcmp(tabKeys[t], kTabKey) != 0) return 0;
            std::lock_guard<std::mutex> lock(g.mutex);
            memcpy(g.working, g.saved, sizeof g.working);
            return 1;
        }
        catch (...)
        {
            return 0;
        }
    }

    //The disk writer for the mod owned INI follows.
    //Broomy.ini is full of comments and ;@ directives, so WritePrivateProfileString is not used.
    //Instead, the value after '=' on the key's line is replaced in place.
    //Every other byte (comments, unknown keys, encoding, line endings) is preserved.
    //The file is finally replaced atomically via a temp file.

    bool ReadWholeFile(const std::wstring& path, std::string& out)
    {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        bool ok = GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart <= 4 * 1024 * 1024;
        if (ok)
        {
            out.resize(static_cast<size_t>(size.QuadPart));
            DWORD read = 0;
            ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) &&
                 read == out.size();
        }
        CloseHandle(f);
        return ok;
    }

    bool WriteWholeFileAtomic(const std::wstring& path, const std::string& data)
    {
        //Write a temp file first and rename over the target, so a failed write never
        //destroys the original ini.
        const std::wstring tmp = path + L".tmp";
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const bool ok = WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                        written == data.size();
        CloseHandle(f);
        if (!ok)
        {
            DeleteFileW(tmp.c_str());
            return false;
        }
        return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }

    void TrimLine(const std::string& text, size_t pos, size_t contentEnd, size_t& b, size_t& e)
    {
        b = pos;
        e = contentEnd;
        while (b < e && (text[b] == ' ' || text[b] == '\t')) ++b;
        while (e > b && (text[e - 1] == ' ' || text[e - 1] == '\t')) --e;
    }

    //Replace key's value with value inside the [settings] section.
    //Insert at the section end when the key is absent.
    //Returns false when no [settings] section exists.
    //All comparisons are case-insensitive, matching Win32 INI semantics.
    bool ReplaceIniValue(std::string& text, const char* key, int value)
    {
        const size_t n = text.size();
        size_t sectionBegin = std::string::npos;
        size_t sectionEnd = n;
        size_t pos = 0;
        while (pos < n)
        {
            const size_t eol = text.find('\n', pos);
            const size_t lineEnd = eol == std::string::npos ? n : eol;
            size_t contentEnd = lineEnd;
            if (contentEnd > pos && text[contentEnd - 1] == '\r') --contentEnd;
            size_t b, e;
            TrimLine(text, pos, contentEnd, b, e);
            if (e > b && text[b] == '[')
            {
                if (sectionBegin != std::string::npos) { sectionEnd = pos; break; }
                static const char kHeader[] = "[settings]";
                if (e - b == sizeof(kHeader) - 1 &&
                    _strnicmp(text.c_str() + b, kHeader, sizeof(kHeader) - 1) == 0)
                    sectionBegin = eol == std::string::npos ? n : eol + 1;
            }
            if (eol == std::string::npos) break;
            pos = eol + 1;
        }
        if (sectionBegin == std::string::npos) return false;

        char needle[64];
        const int needleLen = snprintf(needle, sizeof needle, "%s=", key);
        if (needleLen <= 0) return false;
        pos = sectionBegin;
        while (pos < sectionEnd)
        {
            const size_t eol = text.find('\n', pos);
            const size_t lineEnd = (eol == std::string::npos || eol > sectionEnd) ? sectionEnd : eol;
            size_t contentEnd = lineEnd;
            if (contentEnd > pos && text[contentEnd - 1] == '\r') --contentEnd;
            size_t b, e;
            TrimLine(text, pos, contentEnd, b, e);
            //Key line: starts with key= after leading whitespace and is not a comment.
            if (e > b && text[b] != ';' && text[b] != '#' &&
                e - b >= static_cast<size_t>(needleLen) &&
                _strnicmp(text.c_str() + b, needle, static_cast<size_t>(needleLen)) == 0)
            {
                char buf[32];
                const int len = snprintf(buf, sizeof buf, "%d", value);
                text.replace(b + static_cast<size_t>(needleLen),
                             e - b - static_cast<size_t>(needleLen), buf, static_cast<size_t>(len));
                return true;
            }
            if (eol == std::string::npos || eol >= sectionEnd) break;
            pos = eol + 1;
        }
        //The key is not in the section, so insert at the section end.
        //The line ending style matches the file.
        const char* eolStyle = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        char buf[96];
        const int len = snprintf(buf, sizeof buf, "%s=%d%s", key, value, eolStyle);
        text.insert(sectionEnd, buf, static_cast<size_t>(len));
        return true;
    }

    //Background save thread: waits for save requests and writes the complete copy back to Broomy.ini.
    //On success it updates the saved snapshot that Discard restores from.
    DWORD WINAPI SaveWorker(LPVOID)
    {
        if (!g.saveEvent) return 0;
        for (;;)
        {
            WaitForSingleObject(g.saveEvent, INFINITE);
            if (g.stop.load()) return 0;
            int snapshot[kSettingCount];
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                if (!g.savePending) continue;
                memcpy(snapshot, g.pending, sizeof snapshot);
                g.savePending = false;
            }
            const std::wstring path = Paths::File(BM_INI);
            std::string text;
            if (!ReadWholeFile(path, text))
            {
                LOG_ERR("[cmm] could not read %ls; the save was not written.", BM_INI);
                continue;
            }
            bool allReplaced = true;
            for (uint32_t i = 0; i < kSettingCount; ++i)
                if (!ReplaceIniValue(text, kSettings[i].key, snapshot[i])) allReplaced = false;
            if (!allReplaced)
            {
                LOG_ERR("[cmm] %ls has no [settings] section; the save was not written.", BM_INI);
                continue;
            }
            if (!WriteWholeFileAtomic(path, text))
            {
                LOG_ERR("[cmm] could not write %ls; the save was not written.", BM_INI);
                continue;
            }
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                memcpy(g.saved, snapshot, sizeof g.saved);
            }
            LOG("[cmm] settings saved to %ls; they apply after a game restart.", BM_INI);
        }
    }

    //The background connect thread handles host detection and registration.
    //ASI load order does not guarantee CrimsonModMenu.asi loads before Broomy.
    //So retry up to 60 times (about 30 seconds) waiting for the host to appear.
    //When the host is absent or the handshake fails the mod keeps running standalone,
    //unaffected in any way.
    DWORD WINAPI ConnectWorker(LPVOID)
    {
        HMODULE host = nullptr;
        for (int attempt = 0; attempt < 60 && !g.stop.load(); ++attempt)
        {
            host = GetModuleHandleW(L"CrimsonModMenu.asi");
            if (host) break;
            Sleep(500);
        }
        if (!host)
        {
            LOG("[cmm] CrimsonModMenu.asi is not loaded; Broomy keeps running standalone.");
            return 0;
        }
        //Version negotiation uses the SDK's crimson::v1::LoadApi function.
        //It performs GetProcAddress, version validation and struct_size checks internally,
        //and verifies that every slot advertised in the table is nonnull.
        // Host session is negotiated inside g.session.Register(reg).

        CrimsonModRegistration reg{};
        reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
        reg.struct_size = sizeof(reg);
        reg.mod_id = kModId;
        reg.fallback_name = "Broomy";
        reg.mod_version = BM_VERSION;
        reg.mod_author = "Seth";
        reg.get_mod_info = &GetModInfo;
        reg.get_tabs = &GetTabs;
        reg.get_tab_content = &GetTabContent;
        reg.on_setting_changed = &OnSettingChanged;
        reg.reset_defaults = &OnResetDefaults;
        reg.on_save_config = &OnSaveConfig;

        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            ok = g.session.Register(reg);
        }
        if (!ok)
        {
            LOG_ERR("[cmm] Crimson Mod Menu registration failed; Broomy keeps running standalone.");
            return 0;
        }
        //Install the discard callback when the host supports it.
        //Discard restores working values from the last saved snapshot.
        if (CRIMSON_API_HAS(g.session.Api(), set_discard_callback))
            g.session.Api().set_discard_callback(kModId, &OnDiscard, nullptr);
        LOG_OK("[cmm] registered with Crimson Mod Menu as \"%s\" (author Seth); settings save to %ls.",
               kModId, BM_INI);
        return 0;
    }
}

    void Initialize()
    {
        static std::atomic<bool> started{ false };
        if (started.exchange(true)) return;
        //Read and validate the whole INI first; registration only happens after that.
        LoadFromIni();
        g.saveEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (g.saveEvent)
            g.saveThread = CreateThread(nullptr, 0, SaveWorker, nullptr, 0, nullptr);
        //Connect on a background thread: it neither blocks mod startup nor misses a host
        //that loads later.
        g.connectThread = CreateThread(nullptr, 0, ConnectWorker, nullptr, 0, nullptr);
    }

    void Shutdown(bool processExiting)
    {
        g.stop.store(true);
        if (g.saveEvent) SetEvent(g.saveEvent);
        if (g.connectThread)
        {
            WaitForSingleObject(g.connectThread, 3000);
            CloseHandle(g.connectThread);
            g.connectThread = nullptr;
        }
        if (g.saveThread)
        {
            WaitForSingleObject(g.saveThread, 3000);
            CloseHandle(g.saveThread);
            g.saveThread = nullptr;
        }
        if (g.saveEvent)
        {
            CloseHandle(g.saveEvent);
            g.saveEvent = nullptr;
        }
        std::lock_guard<std::mutex> lock(g.mutex);
        g.session.Unregister(processExiting);
    }

    bool Registered()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        return g.session.IsRegistered();
    }
}
