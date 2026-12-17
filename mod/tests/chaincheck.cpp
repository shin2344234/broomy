// Offline check of farhook::Chain, with no game: build.bat chaincheck.
//
// Three dummy functions sit in this program's own code section, each
// `f(x) = x + 3`. The first is left alone, the second gets what another mod
// writes over an entry, a five-byte `jmp rel32` to its detour, and the third
// gets `mov rax, imm64; jmp rax`. Chain then hooks each one, and the check is
// that the call order is Broomy's detour, then the other mod's detour (for the
// two patched entries), then the original body, with the right result.
#include "game/farhook.h"

#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

// Int3 padding the relay of InstallOverJump goes into. Chain finds it by
// scanning this image's executable sections for a run of 48 int3 bytes.
#pragma section(".text")
__declspec(allocate(".text")) static unsigned char g_pad[512] = {
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
};

// mov rax, rcx; add rax, 1; add rax, 1; add rax, 1; ret
// Whole instructions, none rip-relative, fifteen bytes before the ret, so
// Install can steal twelve.
#define DUMMY_BODY 0x48, 0x89, 0xC8, 0x48, 0x83, 0xC0, 0x01, 0x48, 0x83, 0xC0, 0x01, 0x48, 0x83, 0xC0, 0x01, 0xC3
__declspec(allocate(".text")) static unsigned char g_plain[32] = { DUMMY_BODY };
__declspec(allocate(".text")) static unsigned char g_rel[32] = { DUMMY_BODY };
__declspec(allocate(".text")) static unsigned char g_abs[32] = { DUMMY_BODY };

using Fn = uint64_t (*)(uint64_t);

static const char* g_order[8];
static int g_n = 0;
static void Note(const char* s) { if (g_n < 8) g_order[g_n++] = s; }

// What the game's function does, for the other mod's detour to call.
static uint64_t Body(uint64_t x) { Note("game"); return x + 3; }

// The other mod's detour, which it reaches through its own patch and ends in
// the game's body.
static uint64_t TheirDetour(uint64_t x) { Note("other mod"); return Body(x) ; }

static Fn g_plainOrig, g_relOrig, g_absOrig;
static uint64_t PlainDetour(uint64_t x) { Note("broomy"); return g_plainOrig(x); }
static uint64_t RelDetour(uint64_t x) { Note("broomy"); return g_relOrig(x); }
static uint64_t AbsDetour(uint64_t x) { Note("broomy"); return g_absOrig(x); }

static bool Write(void* dst, const void* src, size_t n)
{
    DWORD old;
    if (!VirtualProtect(dst, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(dst, src, n);
    FlushInstructionCache(GetCurrentProcess(), dst, n);
    VirtualProtect(dst, n, old, &old);
    return true;
}

static int g_fail = 0;
static void Expect(bool ok, const char* what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

// Calls fn(10) and compares the order the notes came in with `want`.
static void Run(const char* label, Fn fn, std::initializer_list<const char*> want)
{
    g_n = 0;
    const uint64_t r = fn(10);
    bool same = r == 13 && g_n == static_cast<int>(want.size());
    int i = 0;
    char line[256];
    int len = snprintf(line, sizeof line, "%s: result %llu, order", label, static_cast<unsigned long long>(r));
    for (int k = 0; k < g_n; ++k) len += snprintf(line + len, sizeof line - len, " %s", g_order[k]);
    for (const char* w : want)
    {
        if (i >= g_n || strcmp(g_order[i], w) != 0) same = false;
        ++i;
    }
    Expect(same, line);
}

int main()
{
    char why[96] = {};
    {
        unsigned char pad[sizeof g_pad];
        memset(pad, 0xCC, sizeof pad);
        Write(g_pad, pad, sizeof pad);
    }

    // 1. An entry nobody touched: Chain installs as Install does.
    Fn plain = reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(g_plain));
    {
        // The plain function has no other detour, so it ends in the dummy's own body.
        g_n = 0;
        Expect(plain(10) == 13, "plain dummy returns 13 before the hook");
        const bool ok = bm::farhook::Chain("plain", reinterpret_cast<uintptr_t>(g_plain), reinterpret_cast<void*>(&PlainDetour),
                                           reinterpret_cast<void**>(&g_plainOrig), why, sizeof why);
        Expect(ok, "Chain installs on an untouched entry");
        if (!ok) printf("  why: %s\n", why);
        else
        {
            g_n = 0;
            const uint64_t r = plain(10);
            Expect(r == 13 && g_n == 1 && strcmp(g_order[0], "broomy") == 0, "untouched entry: detour runs, then the original, result 13");
        }
    }

    // 2. A jmp rel32 another mod wrote: Install refuses it, Chain does not.
    {
        const uintptr_t at = reinterpret_cast<uintptr_t>(g_rel);
        unsigned char jmp[5] = { 0xE9 };
        const int64_t d = static_cast<int64_t>(reinterpret_cast<uintptr_t>(&TheirDetour)) - static_cast<int64_t>(at + 5);
        if (d > INT32_MAX || d < INT32_MIN) { printf("FAIL  the other detour is out of rel32 reach\n"); return 2; }
        const int32_t rel = static_cast<int32_t>(d);
        memcpy(jmp + 1, &rel, 4);
        Write(g_rel, jmp, 5);
        Fn f = reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(g_rel));
        g_n = 0;
        Expect(f(10) == 13 && g_n == 2 && strcmp(g_order[0], "other mod") == 0, "rel32 dummy: the other mod's detour runs, result 13");

        char whyPlain[96] = {};
        void* scratch = nullptr;
        const bool refused = !bm::farhook::Install("rel", at, reinterpret_cast<void*>(&RelDetour), &scratch, whyPlain, sizeof whyPlain);
        Expect(refused, "Install alone refuses the rel32 entry");
        printf("      Install says: %s\n", whyPlain);

        const bool ok = bm::farhook::Chain("rel", at, reinterpret_cast<void*>(&RelDetour), reinterpret_cast<void**>(&g_relOrig),
                                           why, sizeof why);
        Expect(ok, "Chain installs over the rel32 jump");
        if (!ok) printf("  why: %s\n", why);
        else Run("rel32 chained", f, { "broomy", "other mod", "game" });
    }

    // 3. mov rax, imm64; jmp rax, which is what other mods and Install write.
    {
        unsigned char patch[12] = { 0x48, 0xB8 };
        void* to = reinterpret_cast<void*>(&TheirDetour);
        memcpy(patch + 2, &to, 8);
        patch[10] = 0xFF; patch[11] = 0xE0;
        Write(g_abs, patch, sizeof patch);
        Fn f = reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(g_abs));
        g_n = 0;
        Expect(f(10) == 13 && g_n == 2 && strcmp(g_order[0], "other mod") == 0, "abs dummy: the other mod's detour runs, result 13");
        const bool ok = bm::farhook::Chain("abs", reinterpret_cast<uintptr_t>(g_abs), reinterpret_cast<void*>(&AbsDetour),
                                           reinterpret_cast<void**>(&g_absOrig), why, sizeof why);
        Expect(ok, "Chain installs over the absolute jump");
        if (!ok) printf("  why: %s\n", why);
        else Run("abs chained", f, { "broomy", "other mod", "game" });
    }

    // 4. Taking everything out puts the entries back as they were.
    bm::farhook::RemoveAll();
    {
        g_n = 0;
        Expect(plain(10) == 13 && g_n == 0, "RemoveAll: the untouched entry runs the original alone");
        g_n = 0;
        Expect(reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(g_rel))(10) == 13 && g_n == 2 && strcmp(g_order[0], "other mod") == 0,
               "RemoveAll: the rel32 entry runs the other mod's detour and no more");
        g_n = 0;
        Expect(reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(g_abs))(10) == 13 && g_n == 2 && strcmp(g_order[0], "other mod") == 0,
               "RemoveAll: the abs entry runs the other mod's detour and no more");
    }

    printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
