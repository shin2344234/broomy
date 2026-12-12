#pragma once
#include <cstdint>

// Byte patterns and layouts for Crimson Desert exe 1.0.0.3392 (Steam build
// 26308950, the DLC build).
// Each says what it finds and where it was on this exe; the plugin always
// searches and never trusts the offset. private/KNOWLEDGE.md has the story
// behind each one.

namespace bm::sig
{
    // ---- Files -------------------------------------------------------------

    // pa::ResourceLoader (vtable +0x5AAA630). Slot 3 (+0x14A93F0) finds the
    // pack source for a path, slot 14 (+0x14AAA00) checks that one exists.
    // Slot 13 (+0x14AA990), new in 3392, runs the same loop and returns the
    // index of the source that has the path, or -1. Nothing calls either
    // directly, so which one the game asks is not known; gamefile hooks all
    // three.
    inline constexpr const char* kSig_LoaderFindSource =
        "48 89 5C 24 18 48 89 54 24 10 55 56 57 41 56 41 57 48 81 EC 90 00 00 00 41 8B E9 4D";
    inline constexpr const char* kSig_LoaderExists =
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 33 DB 48 8B F2 48 8B F9 39 59 18 76 20 0F 1F 40 00 "
        "48 8B 47 10 48 8B D6 48 8B 0C D8 48 8B 01 FF 50 ?? 84 C0 75 0C";
    inline constexpr const char* kSig_LoaderIndexOf =
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 33 DB 48 8B F2 48 8B F9 39 59 18 76 20 0F 1F 40 00 "
        "48 8B 47 10 48 8B D6 48 8B 0C D8 48 8B 01 FF 50 ?? 84 C0 75 1C";

    // Read, slot 8 (+0x14A9690): (loader, path, buffer, name, u32, u32, u32
    // flags). It finds the source and has it fill the buffer. The path is an
    // engine string: a pointer to a string object whose first field is the
    // char*. Static tables, string tables, UI xml and character
    // descriptions all come through here.
    inline constexpr const char* kSig_ResourceRead =
        "48 89 5C 24 08 57 48 83 EC 40 49 8B D9 49 8B F8 44 8B 8C 24 80 00 00 00 4C 8B C2 48 8D 54 24 30 "
        "E8 ?? ?? ?? ?? 90 48 8B 54 24 30 48 85 D2 74 ?? 48 8B 4A 20";

    // The engine path the table loader hands Read: +0x149F7E0 builds one
    // from a C string (path out, char*, u8 0), +0x3E5120 releases it. The
    // release pattern also matches +0x4F3930, the release of another string
    // type, so the one taken is the one whose empty-string global (the lea
    // at +0x15) is the builder's (the lea at +0x27).
    inline constexpr const char* kSig_MakePath =
        "48 8B C4 48 89 58 18 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 40 01 00 00 45 0F B6 C8 4C 8B C2 "
        "4C 8B F1";
    inline constexpr const char* kSig_ReleasePath =
        "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B F9 48 8B 19 48 8D 35 ?? ?? ?? ?? 48 3B DE 74 ?? 8B 43 10 "
        "85 C0 78";
    inline constexpr unsigned kOff_MakePath_EmptyLea = 0x27;
    inline constexpr unsigned kOff_ReleasePath_EmptyLea = 0x15;

    // The game's allocation idiom, `mov edx,10h; mov ecx,18h; cmp byte
    // [r15],0; je; call A; jmp; call B`: A(size, align) when the thread
    // block's byte +0x1FE is set, B when it is clear (+0x1FD on 2976). Every
    // copy calls the same two (+0x4AF3E08, +0x4AF3D40), so the first will do.
    inline constexpr const char* kSig_AllocIdiom = "BA 10 00 00 00 B9 18 00 00 00 41 80 3F 00 74 07 E8 ?? ?? ?? ?? EB 05 E8";
    inline constexpr unsigned    kOff_AllocIdiom_Set = 16;
    inline constexpr unsigned    kOff_AllocIdiom_Clear = 23;
    // The read buffer's release (+0x154FE50): takes the size off the memory
    // tag's count at [rip] (+0x23, a lea) and frees the data with the free
    // matching the same byte (+0x56 set, +0x74 clear). Unique on this exe.
    inline constexpr const char* kSig_BufferRelease =
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 0F BE 41 10 48 8B D9 3C FF 74 15 44 8B 41 08 8B D0 41 F7 D8 "
        "48 8D 05";
    inline constexpr unsigned    kOff_BufferRelease_TagBytes = 0x23;
    inline constexpr unsigned    kOff_BufferRelease_FreeSet = 0x56;
    inline constexpr unsigned    kOff_BufferRelease_FreeClear = 0x74;

    // The appearance XML loader (+0x2625670), called from
    // AppearanceTableDataAsyncLoadingTask's execute with the task: path as
    // an engine string at +0x18, load result byte at +0x20 (2 loaded), and
    // at +0x28 the loaded buffer, whose first field is the decrypted text.
    // Appearance files stream through the loader's async slot and never
    // reach Read, so this is where the plugin hands over the broom's.
    inline constexpr const char* kSig_AppearanceLoad =
        "48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 08 E2 FF FF B8 F8 1E 00 00";
    inline constexpr unsigned kOff_AppTask_Path = 0x18;
    inline constexpr unsigned kOff_AppTask_Buffer = 0x28;

    // The loader's async load, vtable slot 9 (+0x14A9720): (loader, handle
    // out, u8* status, path, holder, name, three u32). Animations, their LOD
    // copies, blends and skeletons all load through it, the path an engine
    // string of the same kind the path builder makes (both use the empty
    // string at +0x6E92D20). On a job thread it queues an AsyncFileLoadTask
    // that takes its own reference to the path; otherwise it calls Read.
    inline constexpr const char* kRtti_ResourceLoader = ".?AVResourceLoader@pa@@";
    inline constexpr unsigned    kSlot_LoaderAsync = 9;

    // ---- The grant ---------------------------------------------------------

    // The client's request sender (+0x3A5470): send(ctx, buffer, 4, message,
    // u16 length, u8 0, u16 0x10), the message a u16 id, a byte, then the
    // payload. The first twelve bytes are two stores and two pushes. 3392
    // renumbered every message id (2976's in brackets).
    inline constexpr const char* kSig_SendRequest =
        "48 89 5C 24 10 4C 89 4C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 20 45 8B E0 4C 8B F2 4C 8B E9 "
        "E8 ?? ?? ?? ?? BD ?? ?? 00 00";
    // The request messages, each a static descriptor named by its class
    // (.?AVTrocTrLoadingCompleteReq@pa@@ and so on). A registration stub
    // runs `lea rax,[vtable]; mov [descriptor],rax`, and the descriptor holds
    // the u32 4 at +8 and the message id as a u16 at +0xC. 3663 renumbered
    // 199 of 251 messages, so the plugin reads the ids at startup instead of
    // carrying them. On 3576 they were LoadingComplete 0x0877, the wedge
    // choice 0x08F3 and the mount call 0x0A53; on 3663 0x0AE5, 0x0B3F and
    // 0x0C4F. The wedge choice, TrocTrChangeUseItemReserveSlotReq, carries
    // the reserve slot key as the u32 at +5. TrocTrHireMercenaryToTargetReq
    // (0x0A63 on 3576, 0x0A09 on 3663) is u16 id, u8 0, u16 payload length
    // 5, u32 actor id, u8 0, and the server hires that actor for the sender.
    inline constexpr const char* kRtti_ReqLoadingComplete = ".?AVTrocTrLoadingCompleteReq@pa@@";
    inline constexpr const char* kRtti_ReqWedgeChoice = ".?AVTrocTrChangeUseItemReserveSlotReq@pa@@";
    inline constexpr const char* kRtti_ReqMountCall = ".?AVTrocTrFrameEventCallMercenaryReq@pa@@";
    inline constexpr const char* kSig_ReqRegister = "48 8D 05 ?? ?? ?? ?? 48 89 05";
    inline constexpr unsigned kOff_ReqDesc_Four = 0x08;
    inline constexpr unsigned kOff_ReqDesc_Id = 0x0C;

    // The server's hire (+0x2E42400): (clan component, u32* error, u32*
    // actor id, u8, u8). It looks the actor up by id, reads its
    // characterinfo row from the status component (status +0x30), then that
    // row's _mercenaryInfo. The first fifteen bytes are three stores.
    // 3663 dropped the `mov [rsp+8],rcx` and keeps rcx in rsi (+0x2EB77A0);
    // the reads and the lookup call at +0xB0 are unchanged. Both are tried.
    inline constexpr const char* kSig_ServerHire =
        "48 89 5C 24 10 4C 89 44 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C0 "
        "48 81 EC 40 01 00 00 45 0F B6 E9 49 8B F8 4C 8B FA 48 8B F1";
    inline constexpr const char* kSig_ServerHire3576 =
        "48 89 5C 24 10 4C 89 44 24 18 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C0 "
        "48 81 EC 40 01 00 00 45 0F B6 E9 49 8B F8 4C 8B F2";
    // 3999 (+0x301D930): the 3576 head with r12 and r13 swapped, `xor r13d,r13d`
    // moved up and a different frame layout further in. The lookup call is at
    // +0xAF there, the `mov rcx,[rcx+50h]` before it at +0xAB.
    inline constexpr const char* kSig_ServerHire3999 =
        "48 89 5C 24 10 4C 89 44 24 18 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C0 48 81 EC 40 01 "
        "00 00 45 0F B6 E1 49 8B F8 4C 8B F2 45 33 ED 48 8B 71 08";
    // The hire's actor lookup, lookup(manager, out, id), which leaves the
    // actor at out+8 and a found byte at out+0x10. The same body exists five
    // times in the exe, so the one the hire uses is taken from the hire's
    // own call (the E8 at hire+0xB0, after `mov rcx,[rcx+50h]`; +0x48 on
    // 2976) and its prologue checked.
    inline constexpr unsigned    kOff_Hire_LookupCallSig = 0xA8;
    inline constexpr unsigned    kOff_Hire_LookupCall = 0xB0;
    inline constexpr const char* kSig_HireLookupCall = "48 8B 49 50 E8";
    inline constexpr const char* kSig_ActorLookup =
        "44 89 44 24 18 48 89 54 24 10 53 55 56 57 41 56 48 83 EC 30 48 8B FA 48 8B F1";
    inline constexpr unsigned kOff_Lookup_Actor   = 0x08;
    inline constexpr unsigned kOff_Lookup_Found   = 0x10;
    inline constexpr unsigned kOff_Actor_Block    = 0x68;
    inline constexpr unsigned kOff_Actor_Kind     = 0x88;
    inline constexpr unsigned kOff_Kind_Byte      = 0x01;
    inline constexpr unsigned kOff_Block_Status   = 0x20;
    inline constexpr unsigned kOff_Block_Owner    = 0x118;
    inline constexpr unsigned kOff_Owner_Id       = 0x18;
    inline constexpr unsigned kOff_Status_CharRow = 0x30;
    // Where an actor stands: the block's transform, as Master Looter, Glint
    // Spotter and Flight Freedom read it. The world position is at +0x29C
    // with copies at +0x324, +0x3D0 and +0x51C; on a rider and on a mount
    // +0x29C reads zero and +0x324 holds it (Flight Freedom, 19 September).
    // +0xB4 is local to the sub-level, off the world by kilometres on the
    // horizontal and not at all in height (Glint Spotter), or to the parent,
    // whose position is +0xEC while +0xC8 names one.
    //
    // Only +0x29C and +0x324 follow an actor the game is moving. On 2.05.00
    // (13 November 2026) the first call after a load read +0x29C and +0x324
    // as zero on Broomy for 10 s while +0x51C held (x, 0.0, z) 10.4 km from
    // Kliff, the same value at 2, 5 and 10 s, and Broomy was ridden 25 s
    // after that one press. A later call read +0x3D0 at 595.9 at 2 and 5 s
    // while Broomy ran in from 220 m, and again 2314.6 three times over. So
    // +0x3D0 and +0x51C keep an old position while the actor is away from
    // the player, and the [height] probe takes no distance from them.
    inline constexpr unsigned kOff_Block_Transform = 0x1A0;
    inline constexpr unsigned kTf_WorldCopies[]    = { 0x29C, 0x324, 0x3D0, 0x51C };
    inline constexpr unsigned kTf_LiveWorld[]      = { 0x29C, 0x324 };
    // Every position the [height] probe dumps: the world ones, the local ones
    // (+0xB4, copied at +0x12C and +0x63C, Glint Spotter) and the parent's.
    inline constexpr unsigned kTf_Dump[]           = { 0x29C, 0x324, 0x3D0, 0x51C, 0xB4, 0x12C, 0x63C, 0xEC };
    // The entity id, whose top byte is the type tag (B0 for a character),
    // as Glint Spotter and Master Looter read it.
    inline constexpr unsigned kOff_Actor_Eid       = 0x60;
    inline constexpr unsigned kOff_Tf_LocalPos     = 0xB4;
    inline constexpr unsigned kOff_Tf_ParentId     = 0xC8;
    inline constexpr unsigned kOff_Tf_ParentPos    = 0xEC;
    // The hire takes only an actor whose kind byte is 4, 5 or 6 and whose
    // owner id is 0; anything else fails with the error at +0x6CF7AA4.
    inline constexpr uint8_t  kActorKindHireLo = 4;
    inline constexpr uint8_t  kActorKindHireHi = 6;
    inline constexpr uint8_t  kMercTypeHorse   = 1;   // _mercenaryInfo of the wild horses

    // pa::ServerMercenaryClanActorComponent (vtable +0x5EE4898), the
    // server's roster. At +0x18 a map of every owned mercenary, whose count
    // is the component's +0x2C and element pointers its +0x40; an element's
    // entry at +0x10, and the entry's characterinfo row as a u16 at +0x24
    // (+0x20 on 2976), and the actor id of the mercenary while it is out at
    // +0x50 (0 while stored). The server's mount call (+0x2E432F0) reads
    // both. A mount whose entry names an actor is not spawned again when
    // called.
    inline constexpr const char* kRtti_ServerClan = ".?AVServerMercenaryClanActorComponent@pa@@";
    inline constexpr unsigned kOff_Clan_Count   = 0x2C;
    inline constexpr unsigned kOff_Clan_Array   = 0x40;
    inline constexpr unsigned kOff_ClanEl_Entry = 0x10;
    inline constexpr unsigned kOff_ClanEnt_Row  = 0x24;
    inline constexpr unsigned kOff_ClanEnt_Actor = 0x50;

    // 3999 stripped the game's RTTI, so the vtables above are found by a
    // function each one holds (mem::FindDataPointers) when the name search
    // finds nothing. The server roster's vtable has the functions below at
    // slots 4 and 5 (the same bodies on 3850, +0x2FDA7A0 and +0x2FDA800), and
    // the vtable starts four slots before the first.
    inline constexpr const char* kSig_ClanSlot4 =
        "40 53 48 83 EC 20 48 8B D9 66 C7 41 11 00 00 48 83 C1 18 E8 ?? ?? ?? ?? 33 C0 C6 83 D4 00 00 00 00 89 83 90 "
        "00 00 00 89 83 A0 00 00 00 48 89 83 D8 00 00 00 89 83 F0 00 00 00 89 83 C0 00 00 00";
    inline constexpr const char* kSig_ClanSlot5 =
        "45 33 D2 44 89 91 C0 00 00 00 44 89 91 28 01 00 00 48 C7 81 38 01 00 00 FF FF FF FF 48 C7 81 40 01 00 00 FF "
        "FF FF FF 44 89 91 50 01 00 00 45 8B CA";
    inline constexpr unsigned kClan_Slot5 = 5;
    // The three request messages on 3999. Each class's vtable is three
    // qwords, (a, b, function), and the function is unique by its body: the
    // wedge choice and the mount call are deserialisers (+0x2E5DF40 and
    // +0x2E84B80), the loading complete message a jump thunk (+0x2E0BB40).
    // The registration stub loads the vtable start, which is two slots before
    // the function. On 3999 the first two ids were 0x0AC0 and 0x0871.
    // The bytes around that thunk are filler the protector writes anew for each
    // build, so 4014 lost the pattern that ran through them. The function the
    // thunk jumps to has constants that change the same way, but a stretch
    // 0x110 to 0x126 bytes into it is the game's own code, found once on 3732,
    // 3840, 3850, 3999 and 4014. On each of them one registered message jumps
    // to within 0x200 bytes before it, and on the three that have names its
    // name is TrocTrLoadingCompleteReq.
    inline constexpr const char* kSig_ReqBody_LoadingComplete =
        "49 8B 4F 68 44 0F B6 45 77 48 8D 55 7F 48 8B 89 A0 01 00 00 E8 ?? ?? ?? ?? 8B 5D 7F 85 DB";
    inline constexpr unsigned kReqBody_MaxIn = 0x200;
    inline constexpr const char* kSig_ReqFn_WedgeChoice =
        "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 30 FE FF FF 48 81 EC E0 02 00 00 4D 8B F0 48 8B "
        "DA 48 8B F1 4D 8B 78 18 41 0F B7 4F 03";
    // The mount call's pattern was the function of TrocTrFireMercenaryReq, the
    // message next to it, until the 4014 port, so id 0x0BA8 on 3999 was that
    // one. The right function is the same 266 instructions on 3732, 3840,
    // 3850, 3999 (+0x2E84B80) and 4014 (+0x2E84C50), and the pattern is found
    // once on each.
    inline constexpr const char* kSig_ReqFn_MountCall =
        "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 B0 48 81 EC 60 01 00 00 49 8B D8 48 8B FA 4C 8B "
        "F9 4D 8B 70 18 41 0F B7 4E 03 41 0F B7 40 10 48 83 E8 05 48 3B C1 0F 85 ?? ?? ?? ?? 41 80 78 38 00 75 0E B8 "
        "C1 7F 00 00 66 3B C1 0F 82 ?? ?? ?? ?? 41 80 7F 21 00 74 09";
    inline constexpr unsigned kReqFn_VtableBack = 0x10;

    // ---- The call --------------------------------------------------------

    // Broomy is one of VehicleSlot's mounts, the saddle wedge's, after the
    // horses (list 78) and Vehicle_Special (81). The server's side of a
    // wedge press (kReq_WedgeChoice) is (reserve slot component, u32* error,
    // u32 slot key, slot data, ...); for a vehicle slot the slot data's u16
    // at +0xD8 is the chosen mount's mercenary list index (from 2976; this
    // function does not read it on either exe, so 3392 is unchecked). A
    // nonzero error goes back to the client as 0x3F5. Unique at +0x2D78BC0
    // on 3576 and +0x2DECB70 on 3663, where `mov r13,r9` became `mov r12,r9`.
    inline constexpr const char* kSig_ReserveSlotChange =
        "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 20 55 41 54 41 55 41 56 41 57 48 8D AC 24 80 FB FF FF "
        "48 81 EC 80 05 00 00 4D 8B ?? 48 8B F2 4C 8B F1 4C 8B 1D";
    // 3999 (+0x2F4FB00): the same function with r9 saved to the stack at the
    // head (`mov [rsp+20h],r9`) and the register order changed. It is the
    // only hit and calls the same slot data copy as before (+0x95D320).
    inline constexpr const char* kSig_ReserveSlotChange3999 =
        "48 89 5C 24 08 4C 89 4C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 80 FB FF FF 48 81 EC 80 05 00 00 "
        "4C 8B F2 4C 8B F9 4C 8B 1D ?? ?? ?? ?? 45 33 D2 45 39 53";
    inline constexpr unsigned kOff_SlotData_ListIndex = 0xD8;
    inline constexpr uint32_t kSlot_Vehicle = 1000006;   // reserveslot VehicleSlot, the saddle wedge
    inline constexpr uint32_t kSlot_Mechanic = 1000019;  // reserveslot VehicleSlot_Mechanic
    inline constexpr uint32_t kSlot_Dragon = 1000020;    // reserveslot VehicleSlot_Dragon, Blackstar's

    // Slot 78 of the client's chart component checks a chart leaf that
    // carries data: (component, pointer to the token pointer, ...). A token is
    // a u32 leaf id and its arguments. The evaluator reads a leaf's low byte
    // as 0 when it holds, 1 when not, 2 on an error: AND (0x287) and OR
    // (0x288) treat 0 as true and NOT (0x289) swaps 0 and 1. 3392 added 18
    // leaf types, one of them below the skill leaf (2976: AND 0x275, OR
    // 0x276, NOT 0x277).
    inline constexpr const char* kRtti_ClientChartComponent = ".?AVClientCharacterControlActorComponent@pa@@";
    inline constexpr unsigned    kSlot_ChartDataLeaf = 78;
    // The slot is 78 up to 3732 and 79 from 3840 (a slot went in near the
    // start), so callgate finds it by the leaf check's own head.
    inline constexpr const char* kSig_ChartLeaf =
        "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 83 EC 60 4D 8B F1 4D 8B F8 48 8B F2 48 8B E9 "
        "48 8B 79 08 48 8B 02 8B 18";
    // Leaf 0xEE (skill key, 1; 0xED on 2976): Kliff has learned the skill.
    // basic_upper_fall.paac holds (0xEE, 0x5E2) on 3392 where 2976's held
    // (0xED, 0x5E2). Skill 0x5E2 is
    // Skill_CallDragon (0x5E1 Skill_CallVehicle). The falling chart's three
    // call branches (basic_upper_fall) ask it, two of them with no question
    // about the chosen wedge, so a call while falling brings Blackstar
    // whichever wedge is chosen. Its only other askers are dragon calls.
    inline constexpr uint32_t kLeaf_Skill = 0xEE;
    inline constexpr uint32_t kSkill_CallDragon = 0x5E2;

    // The server's handler of the client's movement request (0x0B24, slot 2
    // of TrocTrRotateActorReq's vtable +0x5EDCC08): (this, u32* error,
    // message), the sender actor at message+0. Found at +0x2BE06E0.
    inline constexpr const char* kSig_ServerMoveHandler =
        "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 50 FF FF FF 48 81 EC C0 01 00 00 49 8B F0 48 8B FA "
        "48 8B D9";
    // The sender actor as the hire request's handler (+0x2CACA50) reads it:
    // [+0x88]+1 the kind byte (1 the player), +0x96 a ready byte, and
    // [[+0x68]+0x110] its clan component.
    inline constexpr unsigned kOff_Sender_Kind  = 0x88;
    inline constexpr unsigned kOff_Sender_Ready = 0x96;
    inline constexpr unsigned kOff_Sender_Block = 0x68;
    inline constexpr unsigned kOff_Block_Clan   = 0x110;

    // The client's check before a mount call: it looks the mount's actor up
    // by the id its roster entry names (the E8 at +0x22 to +0x995410,
    // lookup(manager, out, id), out laid out as the hire's), then walks
    // [[[[actor+0x68]+0x118]+8]+0x68]+0x20 to a status object and refuses
    // the call with eErrNoCanCallFailedByDead while its +0x293 or +0x292 is
    // set, or with eErrNoCanCallFailedByGroggy while +0x340 is above 0 and
    // the test at +0x18C57E0 (the E8 at +0xFF, after `mov rcx,rbx`) holds;
    // 3392 moved the three fields by 0x20. The E8 at +0x7E (after `lea
    // rcx,[rbp-38h]`) is +0x1611B90, which lets a lookup result go: it
    // releases the actor only while out+0x10 is set. The pattern starts at
    // +0x8DE838. From Speeder Bike 1.0.3.
    inline constexpr const char* kSig_CallCheck =
        "45 8B 76 50 48 8B 4D ?? 48 8B 01 B2 01 FF 50 20 45 8B C6 48 8D 55 ?? 48 8B 0D ?? ?? ?? ?? 48 8B 49 28 "
        "E8 ?? ?? ?? ?? 48 8B D0";
    inline constexpr unsigned kOff_CallCheck_Lookup = 0x22;
    // On 3999 (+0x963A34) the release call is still at +0x7A and the groggy
    // test moved to +0x10E, the pair that has the groggy field read
    // (`cmp [rbx+340h],0`) at +0xE0.
    // The release call and the groggy test sit at +0x7A and +0xFC on 3576,
    // and at +0x79 and +0xF7 on 3663 (+0x90E02A), where two stack slots moved.
    // The first pair where both match is used.
    inline constexpr unsigned kOff_CallCheck_ReleaseSig[3] = { 0x79, 0x7A, 0x7A };
    inline constexpr unsigned kOff_CallCheck_GroggySig[3] = { 0xF7, 0xFC, 0x10E };
    inline constexpr const char* kSig_CallCheckRelease = "48 8D 4D ?? E8";
    // `mov rcx,rbx; call`, the groggy test, which the game runs under its own
    // reader lock on [[status+8]+8]. The hook goes on the E8, 3 bytes after
    // the start of the pattern. From Speeder Bike.
    inline constexpr const char* kSig_CallCheckGroggy = "48 8B CB E8";
    inline constexpr unsigned kOff_MountComp_Actor = 0x08;
    inline constexpr unsigned kOff_Status_DeadA = 0x292;
    inline constexpr unsigned kOff_Status_DeadB = 0x293;
    inline constexpr unsigned kOff_Status_Groggy = 0x340;

    inline constexpr uint32_t kGrantDelayMs = 3000;    // after loading completes
    inline constexpr uint32_t kGrantRetryMs = 5000;    // after a hire that failed or never came
    inline constexpr int      kGrantTries   = 5;

    // ---- Kliff's lean ----------------------------------------------------

    // A blend motion's update (+0x314E5B0; the addresses below are 2976's), from the blend motion's slot in
    // the motion function table (+0x2E6DAA0, at +0x5B628C8): (blend, dt,
    // measured values indexed by dimension type, character scale, u8 loop,
    // the motion's +0x91), returning the motion's time, which the motion
    // updates only while it is short of its end (+0xF0); the time step
    // (+0x2EB2B30) wraps it only when the loop byte is set. [blend+0x18] is
    // the motion. [blend+0x38]+8 is the blend of the motion it started from,
    // live while its byte +0x15 is 0. When both blends' dimensions match it
    // copies that one's weights, speeds (+0x5C, a float a dimension) and time
    // (+0x2EA9670), evaluating them first, with no smoothing, if that one has
    // none kept (+0x53); otherwise it evaluates its own (+0x2EA98C0) and
    // eases its speeds by _parameterSmoothingFactor (dimension +0x34) over
    // dt, unless the space keeps its first weights (_keepInitialBlendWeights,
    // space +0xE0, set at +0x2EB03D0).
    inline constexpr const char* kSig_BlendUpdate =
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 48 83 EC 70 48 8B 79 38 "
        "4D 8B E0 48 8B E9 C5 F8 29 74 24 60";
    inline constexpr unsigned kOff_Blend_Space  = 0x28;   // the space's +0x28
    inline constexpr unsigned kOff_Blend_From   = 0x38;
    inline constexpr unsigned kOff_Space_Dims     = 0x80;
    inline constexpr unsigned kOff_Space_DimCount = 0x88;
    inline constexpr unsigned kOff_Dim_Type       = 0x28;
    inline constexpr unsigned kOff_Dim_Smoothing  = 0x34;
    // Dimension types, registered at +0x3151340.
    inline constexpr uint32_t kDim_SpeedUpInWorld      = 4;
    inline constexpr uint32_t kDim_SpeedForwardInLocal = 6;
}
