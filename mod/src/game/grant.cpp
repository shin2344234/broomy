#include "game/grant.h"

#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "core/log.h"
#include "game/broomy.h"
#include "game/callgate.h"
#include "game/farhook.h"
#include "game/mem.h"
#include "game/signatures.h"

using namespace bm::sig;

namespace
{
    typedef uint64_t (*FnSend)(uintptr_t ctx, uintptr_t buffer, uintptr_t kind, uintptr_t message, uintptr_t length,
                               uintptr_t a6, uintptr_t a7);
    typedef uint64_t (*FnHire)(uintptr_t clan, uint32_t* error, uint32_t* actorId, uintptr_t flag, uintptr_t flag2);
    typedef uint64_t (*FnLookup)(uintptr_t manager, uintptr_t out, uintptr_t id);
    FnSend   g_sendOriginal = nullptr;
    FnHire   g_hireOriginal = nullptr;
    FnLookup g_lookupOriginal = nullptr;

    constexpr int kHorseList = 78;   // Vehicle_Horse's key, as characterinfo's file holds it

    // The hire takes any unowned actor of kind 4 to 6; only the plugin asked
    // for a horse. A save loaded where no wild horse grazes waited for one
    // (28 September, and Seth on 19 October: "it should be added as soon as
    // i start"), so after kHorseGraceMs the grant takes another wild animal:
    // a list of mounts or animals, never one of people (Mercenary_*) and
    // never an actor with no list, which is where NPCs and monsters sit.
    constexpr DWORD kHorseGraceMs = 4000;
    constexpr int   kNoRank = 9;
    int Rank(int list)
    {
        switch (list)
        {
        case kHorseList: return 0;
        case 65:   // Vehicle: wolves, bulls, wild mounts
        case 81:   // Vehicle_Special: bears, wolves
        case 68:   // Domestic: cows, goats
            return 1;
        case 84:   // Insect
        case 69:   // Fish
            return 2;
        default: return -1;
        }
    }
    const char* ListName(int list)
    {
        switch (list)
        {
        case kHorseList: return "wild horse";
        case 65: return "wild mount";
        case 81: return "wild bear or wolf";
        case 68: return "farm animal";
        case 84: return "insect";
        case 69: return "fish";
        default: return "actor";
        }
    }
    // Unowned actors of kind 4 to 6 the lookup saw while the grant waited,
    // counted by mercenary list (index 255: no list), for the waiting line.
    volatile LONG g_seenByList[256] = {};

    // Loading: each LoadingComplete bumps the sequence, and the roster is
    // checked once per sequence, kGrantDelayMs after it.
    volatile LONG g_loadSeq = 0;
    volatile LONG g_loadedAt = 0;
    volatile LONG g_checkedSeq = 0;
    DWORD         g_retryAt = 0;
    // A save still loading shows one roster where a loaded one shows two:
    // at 07:58:52 on 2 October one roster had no Broomy and 26 seconds later
    // two did. A check that sees fewer waits and looks again, a few times.
    constexpr int kRostersLoaded = 2;
    constexpr int kThinRetries = 15;
    constexpr DWORD kThinRetryMs = 2000;
    int           g_thinChecks = 0;
    LONG          g_thinSeq = 0;
    // While armed, the roster is looked at again this often, and a Broomy
    // that has turned up stands the grant down before it hires a second.
    constexpr DWORD kArmedRecheckMs = 10000;
    DWORD         g_armedCheckAt = 0;

    // Loading a save from inside the game sends no LoadingComplete, so the
    // rosters the last check read are watched as well: when one is gone, or
    // its element array has moved (a reload, or a hire that grew it), the
    // roster is checked again. A check that finds Broomy does nothing, so a
    // check too many costs only the scan.
    // Only the largest roster is watched, the player's: the other one the
    // scan finds moves on its own every second or so (12:03, 28 September).
    struct Seen { uintptr_t clan; uintptr_t array; };
    Seen  g_seen[1];
    int   g_seenCount = 0;
    DWORD g_watchAt = 0;
    // The player's roster as the faint and groggy detours read it, from the
    // game's threads: g_seen[0].clan once a scan has finished, 0 while none
    // has. RosterHas works on locals and sets this once, at its end, so a
    // call during the scan's second or more never sees the scan half done.
    volatile uintptr_t g_playerRoster = 0;
    void SetPlayerRoster(uintptr_t clan)
    {
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_playerRoster), reinterpret_cast<void*>(clan));
    }

    // What each roster held at the last check, for the [roster] lines on why
    // a Broomy in the roster can still be missing from the saddle wedge
    // (bug 1146059: "already in this save's roster" and no Broomy shown). The
    // movement handler notes the player's clan, so a line can say whether
    // Broomy sits in the player's roster or in another one.
    struct RosterSeen
    {
        uintptr_t clan;
        uint32_t  count;
        int       broomyAt;      // Broomy's entry index, -1 for none
        uintptr_t broomyEl, broomyEntry;
        uint32_t  broomyActor;
        int       broomyList;    // the list Broomy's row names, from the file
        uint32_t  horses, special, broomies, noList, other;
    };
    constexpr int kMaxRosters = 64;
    RosterSeen    g_rosters[kMaxRosters];
    int           g_rosterCount = 0;
    volatile uintptr_t g_playerClan = 0;
    uintptr_t     g_playerClanLogged = 0;
    // A check's [roster] lines wait for the player's clan, up to this long
    // after the check, then go out without it.
    constexpr DWORD kRosterReportWaitMs = 30000;
    LONG          g_reportSeq = 0;
    DWORD         g_reportArmedAt = 0;

    // The grant, armed by a check that found no Broomy.
    volatile LONG g_armed = 0;
    volatile LONG g_candidate = 0;      // the last unowned wild horse seen
    volatile LONG g_candidateRow = 0;
    volatile LONG g_candidateRank = kNoRank;
    volatile LONG g_armedAt = 0;        // when the check that found no Broomy armed the grant
    constexpr DWORD kSameLoadMs = 30000;
    DWORD         g_lastNoBroomyAt = 0; // the last check that found no Broomy, 0 after one that found it
    volatile LONG g_target = 0;         // the actor the server was asked to hire
    volatile LONG g_sentAt = 0;
    volatile LONG g_tries = 0;
    volatile LONG g_waitLogged = 0;
    volatile LONG g_rejected[kGrantTries] = {};
    volatile LONG g_checkWindow = 0, g_checks = 0;

    // Where Broomy arrives, for reports of it hanging out of reach or slow to
    // come: after a Broomy call, the actor lookup notes the actors whose row
    // is Broomy's (the first and the latest), the movement handler notes the
    // player (the sender), and once a second for kHeightChecks seconds the
    // log dumps every position field of each (signatures.h, kTf_Dump) and
    // gives the distance from their live world positions. Broomy's actor
    // stands on its root and its clips float the broom about 1.5 m above
    // that, so a broom at rest beside Kliff reads close to his height.
    constexpr DWORD kHeightEveryMs = 1000;
    constexpr int   kHeightChecks = 30;
    volatile LONG   g_calledAt = 0;          // 0 when no call is being watched
    volatile LONG   g_heightLogged = 0;      // checkpoints logged so far
    volatile LONG64 g_broomyActor = 0, g_broomyLatest = 0, g_playerActor = 0;
    volatile LONG   g_broomySwitches = 0;    // times the latest Broomy actor changed

    // When the client's call check last found Broomy out and up (0 for none);
    // the call request it sends follows within a few milliseconds and is sent
    // twice (SendDetour).
    volatile LONG   g_outAtCall = 0;
    constexpr DWORD kOutAtCallMs = 500;
    unsigned char   g_callCopy[256];

    // What the call check's lookup last found, for the groggy test that runs a
    // few instructions later in the same check (GroggyDetour).
    volatile LONG64 g_lookedStatus = 0;
    volatile LONG   g_lookedId = 0;
    volatile LONG   g_lookedAt = 0;
    constexpr DWORD kLookedMs = 500;

    // The mount GroggyDetour last cleared from the roster, and when. The
    // client keeps its own record of the mount that is out, so clearing the
    // server's entry did not change what the next press's lookup found: it
    // found the fainted mount again, the groggy test refused the call again,
    // and every press after the first logged "not found to clear" until a
    // load (Seth, 23 October 2026). The next lookup that finds this actor
    // lets the result go as for a dead mount, once.
    volatile LONG   g_clearedId = 0;
    volatile LONG   g_clearedAt = 0;
    constexpr DWORD kClearedMs = 300000;

    bool g_give = true;   // GiveBroomy; without it the roster is read, never added to

    constexpr int kTfDumpN = sizeof kTf_Dump / sizeof kTf_Dump[0];

    // What one actor's position fields read at the last checkpoint, to mark
    // the ones that held still. Only the server thread's checkpoint touches
    // these.
    struct TfSeen
    {
        uintptr_t actor;
        bool      have[kTfDumpN];
        float     v[kTfDumpN][3];
    };
    TfSeen g_seenBroomy{}, g_seenLatest{}, g_seenMount{}, g_seenPlayer{};

    bool GoodPos(const float* v)
    {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
               !(v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f);
    }

    // Logs every position field of the actor's transform (kTf_Dump), each
    // marked zero, non-finite or unreadable instead of skipped, and "held"
    // when it reads exactly what it read at the last checkpoint. Returns the
    // live world position's field, +0x29C else +0x324, with the position in
    // xyz, or 0 when neither holds one (signatures.h says why the other
    // copies are not used).
    unsigned DumpPosition(const char* who, uintptr_t actor, TfSeen& seen, float* xyz)
    {
        if (seen.actor != actor)
        {
            seen = TfSeen{};
            seen.actor = actor;
        }
        uint32_t eid = 0, pid = 0;
        uintptr_t block = 0, tf = 0;
        const bool eidOk = bm::mem::Read32(actor + kOff_Actor_Eid, &eid);
        if (!bm::mem::ReadPtr(actor + kOff_Actor_Block, &block) ||
            !bm::mem::ReadPtr(block + kOff_Block_Transform, &tf) || !tf)
        {
            LOG("[height]   %s, actor %08X%s at %p: its transform is unreadable (block %p).", who, eid,
                eidOk ? "" : " (id unreadable)", reinterpret_cast<void*>(actor), reinterpret_cast<void*>(block));
            return 0;
        }
        const bool pidOk = bm::mem::Read32(tf + kOff_Tf_ParentId, &pid);
        char line[1536];
        int n = snprintf(line, sizeof line, "%s, actor %08X%s at %p, transform %p, parent id %08X%s:", who, eid,
                         eidOk ? "" : " (id unreadable)", reinterpret_cast<void*>(actor),
                         reinterpret_cast<void*>(tf), pid, pidOk ? "" : " (unreadable)");
        unsigned live = 0;
        for (int i = 0; i < kTfDumpN; ++i)
        {
            const unsigned off = kTf_Dump[i];
            float v[3] = {};
            const bool read = bm::mem::ReadF32x3(tf + off, v);
            const bool held = read && seen.have[i] && memcmp(seen.v[i], v, sizeof v) == 0;
            const char* mark = "";
            if (!read) mark = " unreadable";
            else if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) mark = " non-finite";
            else if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f) mark = " zero";
            if (n > 0 && n < static_cast<int>(sizeof line))
            {
                if (read)
                    n += snprintf(line + n, sizeof line - n, " +0x%X (%.2f, %.2f, %.2f)%s%s%s", off, v[0], v[1], v[2],
                                  mark, held ? " held" : "", i + 1 < kTfDumpN ? "," : ".");
                else
                    n += snprintf(line + n, sizeof line - n, " +0x%X%s%s", off, mark, i + 1 < kTfDumpN ? "," : ".");
            }
            seen.have[i] = read;
            if (read) memcpy(seen.v[i], v, sizeof v);
            if (!live && read && GoodPos(v))
                for (unsigned w : kTf_LiveWorld)
                    if (w == off)
                    {
                        live = off;
                        memcpy(xyz, v, sizeof v);
                    }
        }
        LOG("[height]   %s", line);
        return live;
    }

    // Every lookup while a call is watched: the first actor with Broomy's row
    // stays the one watched, and the latest is kept too, so a Broomy the game
    // swaps for another actor shows in the dump. Counted here, logged at the
    // next checkpoint, since lookups run many times a second.
    void NoteBroomyActor(uintptr_t out)
    {
        if (!g_calledAt) return;
        const int broomy = bm::broomy::Row();
        uint8_t found = 0;
        uintptr_t actor = 0, block = 0, status = 0;
        uint16_t row = 0;
        if (broomy >= 0 && bm::mem::Read8(out + kOff_Lookup_Found, &found) && found &&
            bm::mem::ReadPtr(out + kOff_Lookup_Actor, &actor) && bm::mem::ReadPtr(actor + kOff_Actor_Block, &block) &&
            bm::mem::ReadPtr(block + kOff_Block_Status, &status) && bm::mem::Read16(status + kOff_Status_CharRow, &row) &&
            row == broomy)
        {
            InterlockedCompareExchange64(&g_broomyActor, static_cast<LONG64>(actor), 0);
            if (static_cast<uintptr_t>(g_broomyLatest) != actor)
            {
                InterlockedExchange64(&g_broomyLatest, static_cast<LONG64>(actor));
                InterlockedIncrement(&g_broomySwitches);
            }
        }
    }

    // On the server thread, about 37 times a second.
    void CheckHeight(uintptr_t message)
    {
        const LONG at = g_calledAt;
        if (!at) return;
        uintptr_t sender = 0, kind = 0;
        uint8_t k = 0;
        if (bm::mem::ReadPtr(message, &sender) && bm::mem::ReadPtr(sender + kOff_Sender_Kind, &kind) &&
            bm::mem::Read8(kind + 1, &k) && k == 1)
            InterlockedExchange64(&g_playerActor, static_cast<LONG64>(sender));
        const LONG done = g_heightLogged;
        // Signed: the call's stamp is ORed with 1, so it can lead the clock by 1 ms.
        const LONG since = static_cast<LONG>(GetTickCount() - static_cast<DWORD>(at));
        if (done >= kHeightChecks || since < static_cast<LONG>(kHeightEveryMs * (done + 1))) return;
        if (InterlockedCompareExchange(&g_heightLogged, done + 1, done) != done) return;
        const uintptr_t broomy = static_cast<uintptr_t>(g_broomyActor), latest = static_cast<uintptr_t>(g_broomyLatest),
                        player = static_cast<uintptr_t>(g_playerActor);
        // The clock, not the checkpoint: the checks run on the player's
        // movement messages, so with Kliff standing still they lag it.
        const double secs = since / 1000.0;
        LOG("[height] %.1f s after the call (check %d of %d): Broomy's actor %p, latest %p (%ld changes), Kliff %p.",
            secs, done + 1, kHeightChecks, reinterpret_cast<void*>(broomy), reinterpret_cast<void*>(latest),
            static_cast<long>(g_broomySwitches), reinterpret_cast<void*>(player));
        float b[3] = {}, p[3] = {}, tmp[3] = {};
        const unsigned fb = broomy ? DumpPosition("Broomy", broomy, g_seenBroomy, b) : 0;
        if (latest && latest != broomy) DumpPosition("Broomy as the latest lookup gave it", latest, g_seenLatest, tmp);
        // The mount component's own actor, which the faint check reads.
        uintptr_t block = 0, comp = 0, mount = 0;
        if (broomy && bm::mem::ReadPtr(broomy + kOff_Actor_Block, &block) &&
            bm::mem::ReadPtr(block + kOff_Block_Owner, &comp) && comp &&
            bm::mem::ReadPtr(comp + kOff_MountComp_Actor, &mount) && mount && mount != broomy)
            DumpPosition("Broomy's mount component's actor", mount, g_seenMount, tmp);
        const unsigned fp = player ? DumpPosition("Kliff", player, g_seenPlayer, p) : 0;
        if (!broomy)
            LOG("[height] %.1f s after the call: no lookup has returned an actor with Broomy's row yet.", secs);
        else if (!fb)
            LOG("[height] %.1f s after the call: Broomy has no live world position yet (+0x29C and +0x324 read zero), "
                "so no distance. The +0x3D0 and +0x51C above are not used: on 2.05.00 they kept an old position while "
                "Broomy was away.", secs);
        else if (!fp)
            LOG("[height] %.1f s after the call: Broomy is at (%.1f, %.1f, %.1f) from +0x%X; Kliff has no live world "
                "position.", secs, b[0], b[1], b[2], fb);
        else
        {
            const float dx = b[0] - p[0], dz = b[2] - p[2];
            LOG("[height] %.1f s after the call: Broomy stands %.1f m %s Kliff and %.1f m from him (Broomy at (%.1f, "
                "%.1f, %.1f) from +0x%X, Kliff at (%.1f, %.1f, %.1f) from +0x%X).", secs, fabsf(b[1] - p[1]),
                b[1] >= p[1] ? "above" : "below", sqrtf(dx * dx + dz * dz), b[0], b[1], b[2], fb, p[0], p[1], p[2],
                fp);
        }
        if (done + 1 >= kHeightChecks) InterlockedExchange(&g_calledAt, 0);
    }

    // The swap: while the grant's hire runs, its lookup of that actor points
    // the actor's row at Broomy's; the hire puts it back when it returns.
    volatile LONG g_swapId = 0, g_swapTid = 0;
    uintptr_t     g_swapStatus = 0;
    uint16_t      g_swapOld = 0;

    bool Pending() { return g_armed && g_tries < kGrantTries; }

    bool Rejected(LONG id)
    {
        for (const volatile LONG& r : g_rejected)
            if (r == id) return true;
        return false;
    }

    bool WriteU16(uintptr_t at, uint16_t v)
    {
        DWORD old = 0;
        if (!bm::mem::Readable(at, 2)) return false;
        if (!VirtualProtect(reinterpret_cast<void*>(at), 2, PAGE_READWRITE, &old)) return false;
        *reinterpret_cast<volatile uint16_t*>(at) = v;
        DWORD ignored;
        VirtualProtect(reinterpret_cast<void*>(at), 2, old, &ignored);
        return true;
    }

    bool WriteU32(uintptr_t at, uint32_t v)
    {
        DWORD old = 0;
        if (!bm::mem::Readable(at, 4)) return false;
        if (!VirtualProtect(reinterpret_cast<void*>(at), 4, PAGE_READWRITE, &old)) return false;
        *reinterpret_cast<volatile uint32_t*>(at) = v;
        DWORD ignored;
        VirtualProtect(reinterpret_cast<void*>(at), 4, old, &ignored);
        return true;
    }

    // After the hire, Broomy's roster entry names the wild horse it was
    // hired from as its actor out in the world. That actor stays a wild
    // horse, and after a reload it is gone, but the server does not spawn a
    // mount whose entry names an actor: the call is accepted and nothing
    // comes (Seth, 2 October, a save that lost Broomy while the plugin was
    // out and was given a new one). With the field cleared Broomy is stored
    // and the call spawns it. True when the field was cleared.
    bool StoreBroomy(uintptr_t clan, uint32_t hired)
    {
        const int row = bm::broomy::Row();
        uint32_t count = 0;
        uintptr_t arr = 0;
        if (row < 0 || !bm::mem::Read32(clan + kOff_Clan_Count, &count) || !bm::mem::ReadPtr(clan + kOff_Clan_Array, &arr) ||
            count > 1000)
            return false;
        for (uint32_t k = 0; k < count; ++k)
        {
            uintptr_t el = 0, entry = 0;
            uint16_t r = 0;
            uint32_t actor = 0;
            if (bm::mem::ReadPtr(arr + 8ull * k, &el) && bm::mem::ReadPtr(el + kOff_ClanEl_Entry, &entry) &&
                bm::mem::Read16(entry + kOff_ClanEnt_Row, &r) && r == row &&
                bm::mem::Read32(entry + kOff_ClanEnt_Actor, &actor) && actor == hired)
                return WriteU32(entry + kOff_ClanEnt_Actor, 0);
        }
        return false;
    }

    // Is the actor this lookup found one the hire takes (kind 4 to 6, no
    // owner), and a wild animal? A horse beats any other; among the rest the
    // better rank wins. Runs on the game's thread inside its own lookup, so
    // at most a few hundred a second are looked at.
    void Consider(uintptr_t out, uint32_t id)
    {
        if (!id || static_cast<LONG>(id) == g_candidate || Rejected(static_cast<LONG>(id))) return;
        const LONG now = static_cast<LONG>(GetTickCount() / 1000);
        if (g_checkWindow != now)
        {
            InterlockedExchange(&g_checkWindow, now);
            InterlockedExchange(&g_checks, 0);
        }
        if (InterlockedIncrement(&g_checks) > 300) return;
        uint8_t found = 0, kind = 0;
        uintptr_t actor = 0, kindObj = 0, block = 0, status = 0, owner = 0;
        uint32_t ownerId = 1;
        uint16_t row = 0;
        if (!bm::mem::Read8(out + kOff_Lookup_Found, &found) || !found ||
            !bm::mem::ReadPtr(out + kOff_Lookup_Actor, &actor) ||
            !bm::mem::ReadPtr(actor + kOff_Actor_Kind, &kindObj) || !bm::mem::Read8(kindObj + kOff_Kind_Byte, &kind) ||
            kind < kActorKindHireLo || kind > kActorKindHireHi ||
            !bm::mem::ReadPtr(actor + kOff_Actor_Block, &block) || !bm::mem::ReadPtr(block + kOff_Block_Owner, &owner) ||
            !bm::mem::Read32(owner + kOff_Owner_Id, &ownerId) || ownerId != 0 ||
            !bm::mem::ReadPtr(block + kOff_Block_Status, &status) || !bm::mem::Read16(status + kOff_Status_CharRow, &row))
            return;
        const int list = bm::broomy::MercenaryKey(row);
        if (Pending()) InterlockedIncrement(&g_seenByList[list >= 0 && list < 255 ? list : 255]);
        const int rank = Rank(list);
        if (rank < 0 || (g_candidate && rank > g_candidateRank)) return;
        InterlockedExchange(&g_candidateRow, row);
        InterlockedExchange(&g_candidateRank, rank);
        InterlockedExchange(&g_candidate, static_cast<LONG>(id));
    }

    uint64_t LookupDetour(uintptr_t manager, uintptr_t out, uintptr_t id)
    {
        const uint64_t r = g_lookupOriginal(manager, out, id);
        const LONG armed = g_swapId;
        if (!armed || static_cast<uint32_t>(id) != static_cast<uint32_t>(armed) ||
            static_cast<DWORD>(g_swapTid) != GetCurrentThreadId())
        {
            // Wild horses are noted from the moment a save loads, so the
            // hire can go as soon as the check finds no Broomy.
            if ((Pending() || g_loadSeq != g_checkedSeq) && !g_target) Consider(out, static_cast<uint32_t>(id));
            NoteBroomyActor(out);
            return r;
        }
        InterlockedExchange(&g_swapId, 0);
        const int broomy = bm::broomy::Row();
        uintptr_t actor = 0, block = 0, status = 0;
        uint16_t row = 0;
        if (broomy < 0 || !bm::mem::ReadPtr(out + kOff_Lookup_Actor, &actor) ||
            !bm::mem::ReadPtr(actor + kOff_Actor_Block, &block) ||
            !bm::mem::ReadPtr(block + kOff_Block_Status, &status) ||
            !bm::mem::Read16(status + kOff_Status_CharRow, &row))
        {
            LOG_ERR("[grant] the hire's actor %08X could not be read, so nothing was swapped.", static_cast<uint32_t>(id));
            return r;
        }
        if (WriteU16(status + kOff_Status_CharRow, static_cast<uint16_t>(broomy)))
        {
            g_swapStatus = status;
            g_swapOld = row;
        }
        return r;
    }

    void Miss(LONG target, const char* why)
    {
        const LONG n = InterlockedIncrement(&g_tries);
        if (n >= 1 && n <= kGrantTries) InterlockedExchange(&g_rejected[n - 1], target);
        if (g_candidate == target)
        {
            InterlockedExchange(&g_candidate, 0);
            InterlockedExchange(&g_candidateRank, kNoRank);
        }
        InterlockedExchange(&g_waitLogged, 0);
        InterlockedExchange(&g_target, 0);
        if (n >= kGrantTries)
            LOG_ERR("[grant] %08X %s. That was try %ld of %d, so the grant stops until the next load.",
                    static_cast<uint32_t>(target), why, n, kGrantTries);
        else
            LOG("[grant] %08X %s. Try %ld of %d; the next goes to another wild animal.", static_cast<uint32_t>(target),
                why, n, kGrantTries);
    }

    // The grant hires on the server's own thread, from the handler of the
    // client's movement request (0x0B24), which the server runs about 37
    // times a second on the thread that also runs the mount call. It calls
    // the server's hire as the hire request's own handler (+0x2CACA50) does:
    // (the sender's clan component, u32* error, u32* actor id, 0, 0), and
    // HireDetour does the rest. Sending the hire request (TrocTrHireMercenaryToTargetReq) instead
    // worked only for a horse beside the player: the server dropped the
    // request for any other before its handler ran (2 October, after a
    // save was loaded from inside the game).
    typedef uint64_t (*FnHandler)(uintptr_t self, uint32_t* error, uintptr_t message);
    FnHandler g_moveOriginal = nullptr;

    uint64_t HireDetour(uintptr_t clan, uint32_t* error, uint32_t* actorId, uintptr_t flag, uintptr_t flag2);

    // The sender's clan component, as the hire request's handler reads it:
    // the sender actor is the message's first field; it must be the player
    // (kind byte 1 at [actor+0x88]+1) and ready (+0x96).
    uintptr_t SenderClan(uintptr_t message)
    {
        uintptr_t actor = 0, kind = 0, block = 0, clan = 0;
        uint8_t k = 0, ready = 0;
        if (!bm::mem::ReadPtr(message, &actor) || !bm::mem::ReadPtr(actor + kOff_Sender_Kind, &kind) ||
            !bm::mem::Read8(kind + 1, &k) || k != 1 || !bm::mem::Read8(actor + kOff_Sender_Ready, &ready) || !ready ||
            !bm::mem::ReadPtr(actor + kOff_Sender_Block, &block) || !bm::mem::ReadPtr(block + kOff_Block_Clan, &clan))
            return 0;
        return clan;
    }

    void GrantNow(uintptr_t message)
    {
        if (!Pending() || g_target || bm::broomy::Row() < 0) return;
        const LONG target = g_candidate;
        const DWORD armedFor = GetTickCount() - static_cast<DWORD>(g_armedAt);
        if (target && g_candidateRank > 0 && armedFor < kHorseGraceMs) return;   // a horse may still turn up
        if (!target)
        {
            if (armedFor >= kHorseGraceMs && InterlockedCompareExchange(&g_waitLogged, 1, 0) == 0)
            {
                char seen[256] = {};
                size_t used = 0;
                for (int list = 0; list < 256 && used + 16 < sizeof seen; ++list)
                    if (const LONG n = g_seenByList[list])
                        used += snprintf(seen + used, sizeof seen - used, "%s%s %ld", used ? ", " : "",
                                         list == 255 ? "no list" : std::to_string(list).c_str(), n);
                LOG("[grant] no unowned wild animal is loaded yet, so Broomy waits for the first one the server loads. "
                    "Unowned actors seen by mercenary list: %s.", used ? seen : "none");
            }
            return;
        }
        const uintptr_t clan = SenderClan(message);
        if (!clan || InterlockedCompareExchange(&g_target, target, 0) != 0) return;
        InterlockedExchange(&g_sentAt, static_cast<LONG>(GetTickCount()));
        const int list = bm::broomy::MercenaryKey(static_cast<uint32_t>(g_candidateRow));
        LOG("[grant] hiring %s %08X (characterinfo row %ld, mercenary list %d) as Broomy (row %d).", ListName(list),
            static_cast<uint32_t>(target), g_candidateRow, list, bm::broomy::Row());
        uint32_t error = 0, id = static_cast<uint32_t>(target);
        HireDetour(clan, &error, &id, 0, 0);
        if (g_target == target) Miss(target, "was not hired, for no reason the server gave");
    }

    uint64_t MoveDetour(uintptr_t self, uint32_t* error, uintptr_t message)
    {
        const uint64_t r = g_moveOriginal(self, error, message);
        if (const uintptr_t clan = SenderClan(message); clan && clan != g_playerClan)
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_playerClan), reinterpret_cast<void*>(clan));
        GrantNow(message);
        CheckHeight(message);
        return r;
    }

    // The request ids, read from the game's own message descriptors at
    // install (signatures.h). They stay 0xFFFF, which no message uses, until
    // then.
    uint16_t g_Req_LoadingComplete = 0xFFFF;
    uint16_t g_Req_WedgeChoice = 0xFFFF;
    uint16_t g_Req_MountCall = 0xFFFF;

    struct ReqScan
    {
        uintptr_t vt[3];
        uintptr_t desc[3];
        int       seen[3];
    };

    // `lea rax,[vtable]; mov [descriptor],rax`: the descriptor of each message
    // whose vtable the lea loads.
    bool ReqVisit(uintptr_t hit, void* ctx)
    {
        auto* s = static_cast<ReqScan*>(ctx);
        const uintptr_t vt = bm::mem::RipAt(hit, 7);
        for (int i = 0; i < 3; ++i)
            if (vt == s->vt[i])
            {
                const uintptr_t desc = bm::mem::RipAt(hit + 7, 7);
                if (s->desc[i] != desc) ++s->seen[i];
                s->desc[i] = desc;
            }
        return false;
    }

    // From 3999 the game's classes have no RTTI, so a vtable is found by a
    // function it holds: the function by its bytes, the vtable by the one
    // data qword that points at the function, `back` bytes after its start.
    bool VtableByFunction(const char* sig, unsigned back, uintptr_t* out)
    {
        const uintptr_t fn = bm::mem::FindUnique(sig);
        uintptr_t refs[2] = {};
        if (!fn || bm::mem::FindDataPointers(fn, refs, 2) != 1 || refs[0] < back) return false;
        *out = refs[0] - back;
        return true;
    }

    struct ThunkScan
    {
        uintptr_t body;
        uintptr_t vt;
        int       seen;
    };

    // A registered message whose function is a jump to just before `body`.
    bool ThunkVisit(uintptr_t hit, void* ctx)
    {
        auto* s = static_cast<ThunkScan*>(ctx);
        const uintptr_t vt = bm::mem::RipAt(hit, 7);
        uintptr_t fn = 0;
        uint8_t op = 0;
        if (vt == s->vt || !bm::mem::ReadPtr(vt + kReqFn_VtableBack, &fn) || !bm::mem::Read8(fn, &op) || op != 0xE9)
            return false;
        const uintptr_t to = bm::mem::RipAt(fn, 5);
        if (to < s->body && s->body - to < kReqBody_MaxIn)
        {
            s->vt = vt;
            ++s->seen;
        }
        return false;
    }

    // The loading complete message's vtable on an exe without names.
    bool LoadingCompleteVtable(uintptr_t* out)
    {
        ThunkScan scan = {};
        scan.body = bm::mem::FindUnique(kSig_ReqBody_LoadingComplete);
        if (!scan.body) return false;
        bm::mem::FindIf(kSig_ReqRegister, &ThunkVisit, &scan);
        if (scan.seen != 1) return false;
        *out = scan.vt;
        return true;
    }

    // The server roster's vtable: by name where the exe has the names, else
    // by the functions at its slots 4 and 5.
    bool ClanVtable(uintptr_t* out)
    {
        uintptr_t vt[2] = {};
        if (bm::mem::FindVtablesByName(kRtti_ServerClan, vt, 2) == 1)
        {
            *out = vt[0];
            return true;
        }
        const uintptr_t slot4 = bm::mem::FindUnique(kSig_ClanSlot4);
        uintptr_t start = 0, p4 = 0;
        if (!slot4 || !VtableByFunction(kSig_ClanSlot5, kClan_Slot5 * 8, &start) ||
            !bm::mem::ReadPtr(start + (kClan_Slot5 - 1) * 8, &p4) || p4 != slot4)
            return false;
        *out = start;
        return true;
    }

    bool ReadRequestIds()
    {
        const char* names[3] = { kRtti_ReqLoadingComplete, kRtti_ReqWedgeChoice, kRtti_ReqMountCall };
        const char* sigs[3] = { nullptr, kSig_ReqFn_WedgeChoice, kSig_ReqFn_MountCall };
        ReqScan scan = {};
        for (int i = 0; i < 3; ++i)
        {
            uintptr_t vt[2] = {};
            if (bm::mem::FindVtablesByName(names[i], vt, 2) != 1 &&
                !(vt[0] = 0, sigs[i] ? VtableByFunction(sigs[i], kReqFn_VtableBack, &vt[0])
                                     : LoadingCompleteVtable(&vt[0])))
            {
                LOG_ERR("[grant] the message %s was not found, so Broomy is not given this session.", names[i] + 4);
                return false;
            }
            scan.vt[i] = vt[0];
        }
        bm::mem::FindIf(kSig_ReqRegister, &ReqVisit, &scan);
        uint16_t ids[3] = {};
        for (int i = 0; i < 3; ++i)
        {
            uint32_t four = 0;
            if (scan.seen[i] != 1 || !bm::mem::Read32(scan.desc[i] + kOff_ReqDesc_Four, &four) || four != 4 ||
                !bm::mem::Read16(scan.desc[i] + kOff_ReqDesc_Id, &ids[i]) || ids[i] == 0xFFFF)
            {
                LOG_ERR("[grant] the id of %s could not be read (descriptors found %d), so Broomy is not given this "
                        "session.", names[i] + 4, scan.seen[i]);
                return false;
            }
        }
        g_Req_LoadingComplete = ids[0];
        g_Req_WedgeChoice = ids[1];
        g_Req_MountCall = ids[2];
        LOG("[grant] request ids: loading complete 0x%04X, wedge choice 0x%04X, mount call 0x%04X.", ids[0], ids[1],
            ids[2]);
        return true;
    }

    uint64_t SendDetour(uintptr_t ctx, uintptr_t buffer, uintptr_t kind, uintptr_t message, uintptr_t length,
                        uintptr_t a6, uintptr_t a7)
    {
        uint16_t id = 0;
        if (message && bm::mem::Read16(message, &id) && (id == g_Req_WedgeChoice || id == g_Req_MountCall))
        {
            if (id == g_Req_WedgeChoice)
            {
                uint32_t slot = 0;
                bm::mem::Read32(message + 5, &slot);
                LOG("[wedge] request 0x%04X sent (a wedge was chosen: reserve slot %u).", g_Req_WedgeChoice, slot);
            }
            else
                LOG("[wedge] request 0x%04X sent (the mount is called%s).", g_Req_MountCall,
                    bm::callgate::BroomyChosen() ? ": the saddle wedge holds Broomy" : "");
            if (id == g_Req_MountCall && bm::callgate::BroomyChosen())
            {
                // Each call watches afresh: Broomy's actor is new every time.
                InterlockedExchange64(&g_broomyActor, 0);
                InterlockedExchange64(&g_broomyLatest, 0);
                InterlockedExchange(&g_broomySwitches, 0);
                InterlockedExchange(&g_heightLogged, 0);
                InterlockedExchange(&g_calledAt, static_cast<LONG>(GetTickCount() | 1));
            }
            // A Broomy already out: the game's first call tells it to come by
            // itself, which a broom cannot, and only a later call brings it
            // with the arrival chain the Ride prompt waits for (1.0.5-test15,
            // KNOWLEDGE.md). So the same request goes again at once, while
            // Kliff still plays the call that the server checks it against.
            // Signed: the stamp is ORed with 1, so it can lead the clock by 1 ms,
            // and unsigned that read as 49 days (1.0.5-test16, 16:10:51).
            const LONG out = g_outAtCall;
            const LONG age = static_cast<LONG>(GetTickCount() - static_cast<DWORD>(out));
            const size_t bytes = static_cast<size_t>(length & 0xFFFF);
            if (id == g_Req_MountCall && out && age < static_cast<LONG>(kOutAtCallMs) &&
                InterlockedCompareExchange(&g_outAtCall, 0, out) == out && bytes <= sizeof g_callCopy &&
                bm::mem::ReadBytes(message, g_callCopy, bytes))
            {
                const uint64_t r = g_sendOriginal(ctx, buffer, kind, message, length, a6, a7);
                LOG("[call] Broomy is out, so the call goes to the server twice (%zu bytes).", bytes);
                g_sendOriginal(ctx, buffer, kind, reinterpret_cast<uintptr_t>(g_callCopy), length, a6, a7);
                return r;
            }
        }
        if (id == g_Req_LoadingComplete)
        {
            InterlockedExchange(&g_loadedAt, static_cast<LONG>(GetTickCount()));
            InterlockedIncrement(&g_loadSeq);
            InterlockedExchange(&g_armed, 0);
        }
        return g_sendOriginal(ctx, buffer, kind, message, length, a6, a7);
    }

    uint64_t HireDetour(uintptr_t clan, uint32_t* error, uint32_t* actorId, uintptr_t flag, uintptr_t flag2)
    {
        uint32_t id = 0;
        if (actorId) bm::mem::Read32(reinterpret_cast<uintptr_t>(actorId), &id);
        const bool grant = id && g_target && static_cast<LONG>(id) == g_target && bm::broomy::Row() >= 0;
        if (grant)
        {
            g_swapStatus = 0;
            InterlockedExchange(&g_swapTid, static_cast<LONG>(GetCurrentThreadId()));
            InterlockedExchange(&g_swapId, static_cast<LONG>(id));
        }
        const uint64_t r = g_hireOriginal(clan, error, actorId, flag, flag2);
        if (!grant) return r;
        InterlockedExchange(&g_swapId, 0);
        uint32_t err = 0;
        if (error) bm::mem::Read32(reinterpret_cast<uintptr_t>(error), &err);
        const bool swapped = g_swapStatus != 0;
        if (swapped) WriteU16(g_swapStatus + kOff_Status_CharRow, g_swapOld);
        if (err)
        {
            Miss(static_cast<LONG>(id), "could not be hired");
            return r;
        }
        // Hired either way, so no second try: another would add a second
        // mount.
        InterlockedExchange(&g_armed, 0);
        InterlockedExchange(&g_target, 0);
        if (swapped && !StoreBroomy(clan, id))
            LOG_ERR("[grant] Broomy's roster entry still names horse %08X as out in the world, so calling Broomy may "
                    "bring nothing.", id);
        if (swapped)
            LOG_OK("[grant] Broomy has joined your mounts. Save before you quit.");
        else
            LOG_ERR("[grant] %08X joined your mounts as itself: the hire never looked it up the way it used to. "
                    "No second try this load.", id);
        return r;
    }

    // ---- the roster ------------------------------------------------------

    // Committed private read-write memory, where the game's objects live.
    // Plain loop under SEH: a region can be freed while it is read.
    int ScanRegion(const uint8_t* base, size_t size, uint64_t needle, uintptr_t* out, int room)
    {
        int n = 0;
        __try
        {
            const uint64_t* p = reinterpret_cast<const uint64_t*>(base);
            const size_t count = size / 8;
            for (size_t i = 0; i < count && n < room; ++i)
                if (p[i] == needle) out[n++] = reinterpret_cast<uintptr_t>(p + i);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return n;
    }

    // Every server roster in memory, found by its vtable: how many there
    // are, and whether any lists `row`.
    bool RosterHas(int row, int& rosters)
    {
        rosters = 0;
        uintptr_t vt[2] = {};
        if (!ClanVtable(&vt[0]))
        {
            g_seenCount = 0;
            SetPlayerRoster(0);
            return false;
        }
        uintptr_t hits[64];
        int found = 0;
        MEMORY_BASIC_INFORMATION mbi;
        uintptr_t at = 0x10000;
        while (found < 64 && VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi))
        {
            const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            if (mbi.State == MEM_COMMIT && mbi.Protect == PAGE_READWRITE && mbi.Type == MEM_PRIVATE &&
                mbi.RegionSize < (1ull << 30))
                found += ScanRegion(static_cast<const uint8_t*>(mbi.BaseAddress), mbi.RegionSize, vt[0], hits + found,
                                    64 - found);
            at = base + mbi.RegionSize;
            if (at <= base) break;
        }
        bool has = false;
        uint32_t largest = 0;
        Seen best{};
        int bestCount = 0;
        g_rosterCount = 0;
        for (int i = 0; i < found; ++i)
        {
            uint32_t count = 0;
            uintptr_t arr = 0;
            if (!bm::mem::Read32(hits[i] + kOff_Clan_Count, &count) || !bm::mem::ReadPtr(hits[i] + kOff_Clan_Array, &arr) ||
                count > 1000)
                continue;
            ++rosters;
            if (count > largest)
            {
                largest = count;
                best = { hits[i], arr };
                bestCount = 1;
            }
            RosterSeen s{ hits[i], count, -1, 0, 0, 0, -1, 0, 0, 0, 0, 0 };
            for (uint32_t k = 0; k < count; ++k)
            {
                uintptr_t el = 0, entry = 0;
                uint16_t r = 0;
                if (!bm::mem::ReadPtr(arr + 8ull * k, &el) || !bm::mem::ReadPtr(el + kOff_ClanEl_Entry, &entry) ||
                    !bm::mem::Read16(entry + kOff_ClanEnt_Row, &r))
                    continue;
                const int list = bm::broomy::MercenaryKey(r);
                if (list == kHorseList) ++s.horses;
                else if (list == 81) ++s.special;
                else if (list == 87) ++s.broomies;
                else if (list < 0) ++s.noList;
                else ++s.other;
                if (r != row || s.broomyAt >= 0) continue;
                has = true;
                s.broomyAt = static_cast<int>(k);
                s.broomyEl = el;
                s.broomyEntry = entry;
                s.broomyList = list;
                bm::mem::Read32(entry + kOff_ClanEnt_Actor, &s.broomyActor);
            }
            if (g_rosterCount < kMaxRosters) g_rosters[g_rosterCount++] = s;
        }
        g_seen[0] = best;
        g_seenCount = bestCount;
        SetPlayerRoster(bestCount ? best.clan : 0);
        return has;
    }

    void Hex(uintptr_t at, size_t n, char* out, size_t cap)
    {
        uint8_t raw[0x80] = {};
        if (n > sizeof raw) n = sizeof raw;
        const bool ok = bm::mem::ReadBytes(at, raw, n);
        size_t used = 0;
        for (size_t i = 0; i < n && used + 4 < cap; ++i)
            used += snprintf(out + used, cap - used, ok ? "%02X " : "?? ", raw[i]);
        if (used) out[used - 1] = 0;
    }

    // The [roster] lines for the last check: every roster, whose it is, what
    // it holds by list, Broomy's entry in full, and then the one reason the
    // log can see for a Broomy missing from the saddle wedge.
    void LogRosters(int row)
    {
        const uintptr_t player = g_playerClan;
        g_playerClanLogged = player;
        bool inPlayers = false, inOther = false, playerSeen = false;
        int broomyList = -1;
        uint32_t broomyActor = 0;
        for (int i = 0; i < g_rosterCount; ++i)
        {
            const RosterSeen& s = g_rosters[i];
            const bool mine = player && s.clan == player;
            playerSeen |= mine;
            char broomy[96];
            if (s.broomyAt >= 0)
            {
                (mine ? inPlayers : inOther) = true;
                if (mine || broomyList < 0) broomyList = s.broomyList, broomyActor = s.broomyActor;
                if (s.broomyActor)
                    snprintf(broomy, sizeof broomy, "Broomy is entry %d, actor %08X", s.broomyAt, s.broomyActor);
                else
                    snprintf(broomy, sizeof broomy, "Broomy is entry %d, with no actor out", s.broomyAt);
            }
            else
                snprintf(broomy, sizeof broomy, "no Broomy");
            LOG("[roster] roster %d of %d at %p (%s): %u entries, by list: horses %u, Vehicle_Special %u, Broomy's %u, "
                "other lists %u, rows with no list %u; %s.", i + 1, g_rosterCount, reinterpret_cast<void*>(s.clan),
                mine ? "the player's" : player ? "not the player's" : "the player's is not known yet", s.count,
                s.horses, s.special, s.broomies, s.other, s.noList, broomy);
            if (s.broomyAt >= 0)
            {
                char el[0x20 * 3 + 1] = {}, entry[0x80 * 3 + 1] = {};
                Hex(s.broomyEl, 0x20, el, sizeof el);
                Hex(s.broomyEntry, 0x80, entry, sizeof entry);
                LOG("[roster]   Broomy's element %p: %s", reinterpret_cast<void*>(s.broomyEl), el);
                LOG("[roster]   Broomy's entry %p (row at +0x%X, actor at +0x%X): %s",
                    reinterpret_cast<void*>(s.broomyEntry), kOff_ClanEnt_Row, kOff_ClanEnt_Actor, entry);
            }
        }

        const std::string missing = bm::broomy::WedgeTablesMissing();
        const int listIndex = bm::broomy::ListIndex();
        if (!missing.empty())
            LOG_ERR("[roster] why Broomy may be missing from the saddle wedge: the game does not have Broomy's %s "
                    "(see the [tables] lines), so the wedge has no Broomy list to show.", missing.c_str());
        else if (listIndex < 0)
            LOG_ERR("[roster] why Broomy may be missing from the saddle wedge: Broomy's mercenary list was not built "
                    "(see the [tables] mercenaryinfo line).");
        else if (!inPlayers && !inOther)
            LOG("[roster] why Broomy may be missing from the saddle wedge: no roster holds Broomy (row %d), so the "
                "grant gives one%s.", row, g_give ? "" : " unless GiveBroomy=0");
        else if (broomyList != 87)
            LOG_ERR("[roster] why Broomy may be missing from the saddle wedge: Broomy's row names list %d, not 87, so "
                    "the wedge files it under another list.", broomyList);
        else if (!player || !playerSeen)
            LOG("[roster] Broomy is in a roster, but the player's roster %s, so whose roster holds it cannot be told "
                "from this check.", player ? "was not among the ones found" : "is not known yet (no movement reached "
                "the server)");
        else if (!inPlayers)
            LOG_ERR("[roster] why Broomy may be missing from the saddle wedge: Broomy is in a roster that is not the "
                    "player's, so the wedge, which lists the player's own mounts, has no Broomy. The grant does not "
                    "give a second one while any roster holds Broomy.");
        else
            LOG("[roster] Broomy is in the player's roster on list 87 (index %d) with %s, and all four wedge tables "
                "are Broomy's. If the saddle wedge still shows no Broomy, the [call] lines say which list each press "
                "picks.", listIndex, broomyActor ? "an actor out" : "no actor out");
    }

    uintptr_t CallTarget(uintptr_t call)
    {
        uint8_t op = 0;
        return bm::mem::Read8(call, &op) && op == 0xE8 ? bm::mem::RipAt(call, 5) : 0;
    }

    // True when a roster the last check read is no longer where it was.
    bool RostersChanged(uintptr_t vt)
    {
        for (int i = 0; i < g_seenCount; ++i)
        {
            uintptr_t v = 0, arr = 0;
            if (!bm::mem::ReadPtr(g_seen[i].clan, &v) || v != vt ||
                !bm::mem::ReadPtr(g_seen[i].clan + kOff_Clan_Array, &arr) || arr != g_seen[i].array)
                return true;
        }
        return false;
    }

    // A fainted Broomy (Seth, 21 October: "the broom fainted for some
    // unknown reason. thats not supposed to persist anymore"). Speeder Bike
    // fixed this in 1.0.3 and Broomy never took it: with the row's 1 second
    // cool time the call stayed refused until a reload, because the fainted
    // actor is not loaded again and the roster entry then names no actor.
    // This does the same at the call: when the client's check finds Broomy
    // down, the lookup result is let go as the check itself would, so the
    // check takes its path for a mount that is not out, and the server roster
    // entry's actor id is cleared (StoreBroomy), so the server spawns a fresh
    // Broomy for the call. With Speeder Bike installed both hook this call;
    // each one's detour passes any other row through. Only the dead bytes
    // count, which the game itself reads unlocked. Its groggy test
    // (+0x18C57E0) runs under a reader lock on [[status+8]+8] that a detour
    // here does not hold, and the groggy count reads 2 at every call of a Broomy that
    // is up, so calling it would race on every call; a wrong "groggy" would
    // clear the roster entry of a Broomy still out (review, 21 October). A
    // groggy Broomy is handled by GroggyDetour below, which sits on the game's
    // own locked test.
    typedef uint64_t (*FnCallLookup)(uintptr_t manager, uintptr_t out, uintptr_t id);
    typedef void (*FnReleaseResult)(uintptr_t out);
    FnCallLookup    g_callLookupOriginal = nullptr;
    FnReleaseResult g_releaseResult = nullptr;

    uint64_t CallLookupDetour(uintptr_t manager, uintptr_t out, uintptr_t id)
    {
        const uint64_t r = g_callLookupOriginal(manager, out, id);
        const uintptr_t res = r ? static_cast<uintptr_t>(r) : out;
        const int row = bm::broomy::Row();
        uint8_t found = 0, deadA = 0, deadB = 0;
        uintptr_t actor = 0, block = 0, comp = 0, self = 0, selfBlock = 0, status = 0;
        uint16_t charRow = 0;
        uint32_t groggy = 0;
        if (row < 0 || !bm::mem::Read8(res + kOff_Lookup_Found, &found) || !found ||
            !bm::mem::ReadPtr(res + kOff_Lookup_Actor, &actor) || !bm::mem::ReadPtr(actor + kOff_Actor_Block, &block) ||
            !bm::mem::ReadPtr(block + kOff_Block_Owner, &comp) || !bm::mem::ReadPtr(comp + kOff_MountComp_Actor, &self) ||
            !bm::mem::ReadPtr(self + kOff_Actor_Block, &selfBlock) ||
            !bm::mem::ReadPtr(selfBlock + kOff_Block_Status, &status) ||
            !bm::mem::Read16(status + kOff_Status_CharRow, &charRow) || charRow != row ||
            !bm::mem::Read8(status + kOff_Status_DeadA, &deadA) || !bm::mem::Read8(status + kOff_Status_DeadB, &deadB) ||
            !bm::mem::Read32(status + kOff_Status_Groggy, &groggy))
            return r;
        const LONG cleared = g_clearedAt;
        if (cleared && static_cast<uint32_t>(g_clearedId) == static_cast<uint32_t>(id) &&
            GetTickCount() - static_cast<DWORD>(cleared) <= kClearedMs &&
            InterlockedCompareExchange(&g_clearedAt, 0, cleared) == cleared)
        {
            g_releaseResult(res);
            *reinterpret_cast<uint8_t*>(res + kOff_Lookup_Found) = 0;
            *reinterpret_cast<uintptr_t*>(res + kOff_Lookup_Actor) = 0;
            LOG("[faint] Broomy (actor %08X) fainted at the last call and its roster entry is cleared, so this "
                "call brings a fresh Broomy (dead %u %u, groggy %d).",
                static_cast<uint32_t>(id), deadA, deadB, static_cast<int32_t>(groggy));
            return r;
        }
        if (!deadA && !deadB)
        {
            LOG("[faint] Broomy (actor %08X) is up at the call (dead %u %u, groggy %d).",
                static_cast<uint32_t>(id), deadA, deadB, static_cast<int32_t>(groggy));
            InterlockedExchange(&g_outAtCall, static_cast<LONG>(GetTickCount() | 1));
            InterlockedExchange64(&g_lookedStatus, static_cast<LONG64>(status));
            InterlockedExchange(&g_lookedId, static_cast<LONG>(id));
            InterlockedExchange(&g_lookedAt, static_cast<LONG>(GetTickCount() | 1));
            return r;
        }
        const uintptr_t roster = g_playerRoster;
        const bool stored = roster && StoreBroomy(roster, static_cast<uint32_t>(id));
        if (!stored)
        {
            LOG_ERR("[faint] Broomy (actor %08X) is down at the call (dead %u %u, groggy %d), but its "
                    "roster entry was not found to clear, so the game refuses the call.",
                    static_cast<uint32_t>(id), deadA, deadB, static_cast<int32_t>(groggy));
            return r;
        }
        g_releaseResult(res);
        // The result is the check's own stack object.
        *reinterpret_cast<uint8_t*>(res + kOff_Lookup_Found) = 0;
        *reinterpret_cast<uintptr_t*>(res + kOff_Lookup_Actor) = 0;
        LOG("[faint] Broomy (actor %08X) is down at the call (dead %u %u, groggy %d); its roster entry "
            "is cleared, so the call brings a fresh one.",
            static_cast<uint32_t>(id), deadA, deadB, static_cast<int32_t>(groggy));
        return r;
    }

    // A groggy Broomy (Buxunqingmo met "Cannot summon because it's fainted"
    // and, other times, "because it's dead"; the game's text has both, which
    // fits eErrNoCanCallFailedByGroggy and eErrNoCanCallFailedByDead, a match
    // inferred from the names and not proven). CallLookupDetour above cannot
    // see this one: the dead bytes are clear. The game takes its reader lock
    // on [[status+8]+8] right after the lookup and, when +0x320 is above 0,
    // runs the groggy test (+0x1794ED0) under it, the E8 at +0x7FD117. This
    // detour sits on that one call, so the test runs exactly as the game runs
    // it, under the game's lock, and the detour only reads the answer. When
    // it says groggy for the mount the lookup just found, the roster entry's
    // actor id is cleared as for a dead one. The game still refuses this
    // press (the result is not changed, since what the check does with a
    // mount that is out and "not groggy" is untested), and the next press
    // finds no mount out and brings a fresh Broomy, as after a load. Ported
    // from Speeder Bike's GroggyDetour (22 October). Each mod keeps its own
    // g_looked*, set only for its own mount's row, so with both installed
    // each detour passes the other's status through.
    typedef bool (*FnGroggy)(uintptr_t status);
    FnGroggy g_groggyOriginal = nullptr;

    bool GroggyDetour(uintptr_t status)
    {
        const bool groggy = g_groggyOriginal(status);
        const LONG at = g_lookedAt;
        if (!groggy || !at || static_cast<LONG64>(status) != g_lookedStatus ||
            static_cast<LONG>(GetTickCount() - static_cast<DWORD>(at)) > static_cast<LONG>(kLookedMs))
            return groggy;
        const uint32_t id = static_cast<uint32_t>(InterlockedExchange(&g_lookedId, 0));
        InterlockedExchange(&g_lookedAt, 0);
        InterlockedExchange64(&g_lookedStatus, 0);
        InterlockedExchange(&g_outAtCall, 0);   // this press is refused, so nothing follows to send twice
        uint32_t groggyValue = 0;
        bm::mem::Read32(status + kOff_Status_Groggy, &groggyValue);
        const uintptr_t roster = g_playerRoster;
        if (id && roster && StoreBroomy(roster, id))
        {
            InterlockedExchange(&g_clearedId, static_cast<LONG>(id));
            InterlockedExchange(&g_clearedAt, static_cast<LONG>(GetTickCount() | 1));
            LOG("[faint] Broomy (actor %08X) is groggy at the call (groggy %d); its roster entry is cleared. The game "
                "refuses this call, and the next one brings a fresh Broomy.", id, static_cast<int32_t>(groggyValue));
        }
        else
            LOG_ERR("[faint] Broomy (actor %08X) is groggy at the call (groggy %d), but its roster entry was not found "
                    "to clear, so it waits as the game says.", id, static_cast<int32_t>(groggyValue));
        return groggy;
    }

    void InstallCallCheck()
    {
        size_t hits = 0;
        const uintptr_t at = bm::mem::FindUnique(kSig_CallCheck, &hits);
        // The first build's pair of release and groggy offsets that both match.
        int pair = -1;
        for (int i = 0; at && pair < 0 && i < 3; ++i)
            if (bm::mem::MatchAt(at + kOff_CallCheck_ReleaseSig[i], kSig_CallCheckRelease) &&
                bm::mem::MatchAt(at + kOff_CallCheck_GroggySig[i], kSig_CallCheckGroggy))
                pair = i;
        const uintptr_t release = pair >= 0 ? CallTarget(at + kOff_CallCheck_ReleaseSig[pair] + 4) : 0;
        if (!at || !release)
        {
            LOG_ERR("[faint] the mount call's check was found %zu times (release %s), so a fainted Broomy waits as the "
                    "game says.", hits, release ? "found" : "missing");
            return;
        }
        g_releaseResult = reinterpret_cast<FnReleaseResult>(release);
        char why[96] = {};
        if (!bm::farhook::InstallOverJump("mount call check lookup", at + kOff_CallCheck_Lookup,
                                          reinterpret_cast<void*>(&CallLookupDetour),
                                          reinterpret_cast<void**>(&g_callLookupOriginal), why, sizeof why))
        {
            LOG_ERR("[faint] could not hook the mount call's check (%s), so a fainted Broomy waits as the game says.", why);
            return;
        }
        LOG("[faint] a call while Broomy is down brings a fresh one.");
        if (!bm::farhook::InstallOverJump("mount call check groggy test", at + kOff_CallCheck_GroggySig[pair] + 3,
                                          reinterpret_cast<void*>(&GroggyDetour),
                                          reinterpret_cast<void**>(&g_groggyOriginal), why, sizeof why))
        {
            LOG_ERR("[faint] could not hook the groggy test (%s), so a groggy Broomy waits as the game says.", why);
            return;
        }
        LOG("[faint] a call while Broomy is groggy clears it, and the call after that brings a fresh one.");
    }
}

namespace bm::grant
{
    bool Install(bool give)
    {
        g_give = give;
        const uintptr_t send = mem::FindUnique(kSig_SendRequest);
        uintptr_t hire = mem::FindUnique(kSig_ServerHire);
        if (!hire) hire = mem::FindUnique(kSig_ServerHire3576);
        if (!hire) hire = mem::FindUnique(kSig_ServerHire3999);
        const uintptr_t move = mem::FindUnique(kSig_ServerMoveHandler);
        // The lookup call is at +0xB0 up to 3732 and +0xB3 on 3840, so the
        // first `mov rcx,[rcx+50h]; call` in a short window whose target has
        // the lookup's head is taken.
        uintptr_t lookup = 0;
        for (unsigned off = kOff_Hire_LookupCallSig; hire && !lookup && off <= kOff_Hire_LookupCallSig + 0x10; ++off)
            if (mem::MatchAt(hire + off, kSig_HireLookupCall))
            {
                const uintptr_t target = CallTarget(hire + off + 4);
                if (target && mem::MatchAt(target, kSig_ActorLookup)) lookup = target;
            }
        if (!send || !hire || !lookup || !move || !mem::MatchAt(lookup, kSig_ActorLookup))
        {
            LOG_ERR("[grant] the request sender (%s), the server's hire (%s), its actor lookup (%s) or the server's "
                    "movement handler (%s) was not found, so Broomy is not given this session.",
                    send ? "found" : "missing", hire ? "found" : "missing", lookup ? "found" : "missing",
                    move ? "found" : "missing");
            return false;
        }
        if (!ReadRequestIds()) return false;
        char why[96] = {}, why2[96] = {}, why3[96] = {}, why4[96] = {};
        const bool a = farhook::Chain("request sender", send, reinterpret_cast<void*>(&SendDetour),
                                        reinterpret_cast<void**>(&g_sendOriginal), why, sizeof why);
        const bool b = a && farhook::Chain("server hire", hire, reinterpret_cast<void*>(&HireDetour),
                                           reinterpret_cast<void**>(&g_hireOriginal), why2, sizeof why2);
        const bool c = b && farhook::Chain("actor lookup", lookup, reinterpret_cast<void*>(&LookupDetour),
                                           reinterpret_cast<void**>(&g_lookupOriginal), why3, sizeof why3);
        const bool d = c && farhook::Chain("server movement handler", move, reinterpret_cast<void*>(&MoveDetour),
                                           reinterpret_cast<void**>(&g_moveOriginal), why4, sizeof why4);
        if (!d)
        {
            // The hooks go in one after another and stop at the first failure,
            // so exactly one of the four reasons is filled in.
            const char* failed = !a ? "request sender" : !b ? "server hire" : !c ? "actor lookup" : "server movement handler";
            const char* reason = !a ? why : !b ? why2 : !c ? why3 : why4;
            LOG_ERR("[grant] could not hook the %s (%s), so Broomy is not given this session.", failed,
                    reason[0] ? reason : "no reason given");
            return false;
        }
        InstallCallCheck();
        LOG("[grant] ready: %u seconds after a save loads, the roster is checked for Broomy.",
            static_cast<unsigned>(kGrantDelayMs / 1000));
        return true;
    }
}

namespace bm::grant
{
    void Tick()
    {
        const DWORD now0 = GetTickCount();
        // The [roster] lines for the last check, once the player's clan is
        // known, and again whenever it changes (another save loaded).
        if ((g_reportSeq && (g_playerClan || now0 - g_reportArmedAt >= kRosterReportWaitMs)) ||
            (!g_reportSeq && g_rosterCount && g_playerClan && g_playerClan != g_playerClanLogged))
        {
            g_reportSeq = 0;
            const int row = broomy::Row();
            int rosters = 0;
            if (row >= 0)
            {
                RosterHas(row, rosters);
                LogRosters(row);
            }
        }
        if (g_seenCount && g_loadSeq == g_checkedSeq && now0 - g_watchAt >= 2000)
        {
            g_watchAt = now0;
            uintptr_t vt[2] = {};
            if (ClanVtable(&vt[0]) && RostersChanged(vt[0]))
            {
                g_seenCount = 0;
                SetPlayerRoster(0);
                InterlockedExchange(&g_armed, 0);
                InterlockedExchange(&g_loadedAt, static_cast<LONG>(now0));
                InterlockedIncrement(&g_loadSeq);
                LOG("[grant] the roster moved (a save loaded, or it grew); checking it again in %u seconds.",
                    static_cast<unsigned>(kGrantDelayMs / 1000));
            }
        }
        if (g_armed && !g_target && now0 - g_armedCheckAt >= kArmedRecheckMs)
        {
            g_armedCheckAt = now0;
            const int broomyRow = broomy::Row();
            int rosters = 0;
            if (broomyRow >= 0 && RosterHas(broomyRow, rosters))
            {
                InterlockedExchange(&g_armed, 0);
                InterlockedExchange(&g_candidate, 0);
                InterlockedExchange(&g_candidateRank, kNoRank);
                LOG("[grant] Broomy is in the roster after all (%d roster%s), so nothing is given.", rosters,
                    rosters == 1 ? "" : "s");
            }
        }
        const LONG seq = g_loadSeq;
        if (!seq || seq == g_checkedSeq) return;
        const DWORD now = GetTickCount();
        if (now - static_cast<DWORD>(g_loadedAt) < kGrantDelayMs || (g_retryAt && static_cast<LONG>(now - g_retryAt) < 0))
            return;
        const int row = broomy::Row();
        if (row < 0)
        {
            g_checkedSeq = seq;
            LOG_ERR("[grant] Broomy has no characterinfo row this session (see the [tables] lines), so there is nothing "
                    "to give.");
            return;
        }
        const DWORD t0 = GetTickCount();
        int rosters = 0;
        const bool has = RosterHas(row, rosters);
        const DWORD took = GetTickCount() - t0;
        if (!rosters)
        {
            g_retryAt = now + kThinRetryMs;
            LOG("[grant] no roster found in memory yet (%lu ms); looking again in 2 seconds.", took);
            return;
        }
        if (g_thinSeq != seq)
        {
            g_thinSeq = seq;
            g_thinChecks = 0;
        }
        if (!has && rosters < kRostersLoaded && g_thinChecks < kThinRetries)
        {
            ++g_thinChecks;
            g_retryAt = now + kThinRetryMs;
            LOG("[grant] only %d roster in memory and no Broomy in it; the save may still be loading, so looking again "
                "in 2 seconds.", rosters);
            return;
        }
        g_checkedSeq = seq;
        g_retryAt = 0;
        g_reportSeq = seq;
        g_reportArmedAt = GetTickCount();
        if (has)
        {
            g_lastNoBroomyAt = 0;
            LOG("[grant] Broomy (row %d) is already in this save's roster (%d roster%s looked through in %lu ms), so "
                "nothing is given.", row, rosters, rosters == 1 ? "" : "s", took);
            return;
        }
        if (!g_give)
        {
            LOG("[grant] this save has no Broomy (%d roster%s looked through in %lu ms), and GiveBroomy=0, so none is "
                "given.", rosters, rosters == 1 ? "" : "s", took);
            return;
        }
        // A load sends LoadingComplete up to four times about 5 s apart, and
        // each one disarms the grant until the next check (19 October: four
        // checks from 13:47:49 to 13:48:04, the hire at 13:48:09). A check
        // that follows another within kSameLoadMs carries on where that one
        // was, so the wait for a horse runs once per load. Once the tries are
        // used up a check starts over, since another save loaded within
        // kSameLoadMs would otherwise never be given Broomy (Miss() tells the
        // player the grant waits for the next load).
        const DWORD nowArm = GetTickCount();
        if (g_lastNoBroomyAt && nowArm - g_lastNoBroomyAt < kSameLoadMs && g_tries < kGrantTries)
        {
            g_lastNoBroomyAt = nowArm;
            g_armedCheckAt = nowArm;
            InterlockedExchange(&g_target, 0);
            InterlockedExchange(&g_armed, 1);
            return;
        }
        g_lastNoBroomyAt = nowArm;
        // The last wild animal seen while the save loaded stays the
        // candidate: a hire of one that has gone fails and the next is tried.
        InterlockedExchange(&g_tries, 0);
        InterlockedExchange(&g_target, 0);
        InterlockedExchange(&g_waitLogged, 0);
        for (volatile LONG& r : g_rejected) InterlockedExchange(&r, 0);
        for (volatile LONG& n : g_seenByList) InterlockedExchange(&n, 0);
        g_armedCheckAt = GetTickCount();
        InterlockedExchange(&g_armedAt, static_cast<LONG>(g_armedCheckAt));
        InterlockedExchange(&g_armed, 1);
        LOG("[grant] this save has no Broomy (%d roster%s looked through in %lu ms). A wild horse the server has "
            "loaded is hired as Broomy, or after %u seconds any unowned wild animal.", rosters, rosters == 1 ? "" : "s",
            took, static_cast<unsigned>(kHorseGraceMs / 1000));
    }
}
