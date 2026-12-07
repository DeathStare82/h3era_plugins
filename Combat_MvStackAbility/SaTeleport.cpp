// Stack ability: teleport like Devils (the game's own Devil move), with optional effects.
#include "SaCore.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace msa
{
namespace
{
constexpr INT32 MAX_CREATURE_TYPES = 4096;

// ------------------------------------------------------------------------------------------------
// Teleport
// ------------------------------------------------------------------------------------------------
// Devils move with 0x4B4BF0 instead of walking (0x441CC0) or flying (0x4B4720): the creature plays its
// "start moving" group (20) where it stands and its "stop moving" group (21) where it arrives, with nothing in
// between. Reaching a hex works as for flyers (obstacles, other stacks, walls and moat do not matter): the game
// asks "is it a Devil?" in three places, which WoG turned into calls that also answer yes for creature 153.
constexpr UINT MOVE_KIND = 0x4456D7;        // in 0x445670 (move a stack): "mov ecx,[esi+84h]", the flyer test
constexpr UINT MOVE_WALK = 0x445725;        // the walking branch
constexpr UINT MOVE_END = 0x445765;         // epilogue returning al
constexpr UINT REACH_A = 0x4B301C;          // in 0x4B2FF0 (walking path search): devil test
constexpr UINT REACH_A_TELEPORT = 0x4B3159; // flyers and devils skip the search
constexpr UINT REACH_A_WALK = 0x4B302E;
constexpr UINT REACH_B = 0x4B3736;          // in 0x4B3160 (reach search): devil test
constexpr UINT REACH_B_TELEPORT = 0x4B3740; // the flyers' branch
constexpr UINT REACH_B_WALK = 0x4B376B;
constexpr UINT PATH_PREPARE = 0x4B4420;     // (stack, hex, 0) -> BOOL8, as the devils' branch at 0x44574B
constexpr UINT TELEPORT_MOVE = 0x4B4BF0;    // (stack, hex, flag): the devils' move

std::vector<INT8> typeTeleport; // -1 = as the game (Devils yes), 0 = no, 1 = yes; kept for the whole session
INT8 stackTeleport[STACK_IDS];  // per battle, -1 = as its type

struct TeleportFx
{
    std::string departDef, arriveDef, departWav, arriveWav;
    INT32 position = 0;
    INT32 delay = 0; // ms per frame, 0 = 100
};
std::map<INT32, TeleportFx> teleportFx; // by creature type, -1 = every other type

bool NativeTeleporter(INT32 type)
{
    return type == 54 || type == 55 || type == 153; // Devil, Arch Devil, WoG's 153 (WoG IsDevil1)
}

INT32 TypeTeleport(INT32 type)
{
    return type >= 0 && type < INT32(typeTeleport.size()) ? typeTeleport[type] : -1;
}

// -1 = leave it to the game, 0 = must not teleport, 1 = must teleport
INT32 TeleportOverride(const H3CombatCreature *stack)
{
    if (!stack)
        return -1;
    const INT32 id = StackId(stack);
    if (id >= 0 && id < STACK_IDS && stackTeleport[id] >= 0)
        return stackTeleport[id];
    return TypeTeleport(Field<INT32>(stack, st::TYPE));
}

INT32 TeleportEffective(const H3CombatCreature *stack)
{
    const INT32 forced = TeleportOverride(stack);
    if (forced >= 0)
        return forced;
    return NativeTeleporter(Field<INT32>(stack, st::TYPE)) ? 1 : 0;
}

const TeleportFx *FxFor(INT32 type)
{
    auto it = teleportFx.find(type);
    if (it == teleportFx.end())
        it = teleportFx.find(-1);
    return it == teleportFx.end() ? nullptr : &it->second;
}

void PlayTeleportFx(H3CombatManager *combat, H3CombatCreature *stack, const std::string &defName,
                    const std::string &wav, INT32 position, INT32 delay)
{
    if (!CanAnimate(combat) || !IsLive(stack))
        return;
    if (defName.empty())
    {
        PlaySoundName(wav.c_str());
        return;
    }
    H3LoadedDef *def = H3LoadedDef::Load(defName.c_str());
    if (!def)
    {
        ShowError("MSA teleport effect", "DEF not found", defName.c_str());
        return;
    }
    if (DefGroupFrames(def, 0) <= 0 || !PlayDefOnStacks(combat, def, &stack, 1, position, delay, wav.c_str()))
        PlaySoundName(wav.c_str());
    def->Dereference();
}

bool Teleport(H3CombatManager *combat, H3CombatCreature *stack, INT32 hex, INT32 flag)
{
    Field<INT32>(stack, st::DESTINATION) = hex;
    if (!THISCALL_3(BOOL8, PATH_PREPARE, stack, hex, 0))
        return false;
    const TeleportFx *fx = FxFor(Field<INT32>(stack, st::TYPE));
    if (fx)
        PlayTeleportFx(combat, stack, fx->departDef, fx->departWav, fx->position, fx->delay);
    THISCALL_3(void, TELEPORT_MOVE, stack, Field<INT32>(stack, st::DESTINATION), flag);
    if (fx)
        PlayTeleportFx(combat, stack, fx->arriveDef, fx->arriveWav, fx->position, fx->delay);
    return true;
}

// 0x4456D7, in the move function after it has checked the hex: esi = stack, edi = hex, [ebp+0Ch] = flag.
int __stdcall HookMoveKind(LoHook *, HookContext *c)
{
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    const INT32 forced = TeleportOverride(stack);
    if (forced < 0)
        return EXEC_DEFAULT;
    if (forced == 0)
    {
        // Flyers keep flying; only a creature the game itself teleports has to be sent walking.
        if ((Field<UINT32>(stack, st::FLAGS) & flag::FLYER) || !NativeTeleporter(Field<INT32>(stack, st::TYPE)))
            return EXEC_DEFAULT;
        c->return_address = MOVE_WALK;
        return NO_EXEC_DEFAULT;
    }
    H3CombatManager *combat = H3CombatManager::Get();
    const INT32 flag = *reinterpret_cast<INT32 *>(c->ebp + 0xC);
    c->eax = Teleport(combat, stack, INT32(c->edi), flag) ? 1 : 0;
    c->return_address = MOVE_END;
    return NO_EXEC_DEFAULT;
}

int ReachDecision(HookContext *c, H3CombatCreature *stack, UINT teleportAddress, UINT walkAddress)
{
    const INT32 forced = TeleportOverride(stack);
    if (forced < 0)
        return EXEC_DEFAULT;
    if (forced == 0 && !NativeTeleporter(Field<INT32>(stack, st::TYPE)))
        return EXEC_DEFAULT; // the game's own answer is already "no" (flyers never get here)
    c->return_address = forced ? teleportAddress : walkAddress;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookReachA(LoHook *, HookContext *c) // edi = stack
{
    return ReachDecision(c, reinterpret_cast<H3CombatCreature *>(c->edi), REACH_A_TELEPORT, REACH_A_WALK);
}

int __stdcall HookReachB(LoHook *, HookContext *c) // ecx = stack
{
    return ReachDecision(c, reinterpret_cast<H3CombatCreature *>(c->ecx), REACH_B_TELEPORT, REACH_B_WALK);
}

INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

// !!FU(MSA_SetStackTeleport):P(stack)/(1 = teleports, 0 = does not (Devils too), -1 = as its unit);
void __stdcall OnSetStackTeleport(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id >= 0 && id < STACK_IDS)
        stackTeleport[id] = INT8(Clamp(Era::x[2], -1, 1));
}

// !!FU(MSA_GetStackTeleport):P(stack)/?(1 = teleports now, 0 = does not)/?(stack setting, -1 = as its unit);
void __stdcall OnGetStackTeleport(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    H3CombatCreature *stack = StackById(Combat(), id);
    Era::x[2] = stack ? TeleportEffective(stack) : 0;
    Era::x[3] = id >= 0 && id < STACK_IDS ? stackTeleport[id] : -1;
}

// !!FU(MSA_SetUnitTeleport):P(creature)/(1 = teleports, 0 = does not, -1 = as the game: only Devils);
void __stdcall OnSetUnitTeleport(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (type < 0 || type >= MAX_CREATURE_TYPES)
        return;
    if (INT32(typeTeleport.size()) <= type)
        typeTeleport.resize(type + 1, -1);
    typeTeleport[type] = INT8(Clamp(Era::x[2], -1, 1));
}

// !!FU(MSA_GetUnitTeleport):P(creature)/?(1/0 in effect)/?(setting: -1 as the game, 0, 1);
void __stdcall OnGetUnitTeleport(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    const INT32 setting = TypeTeleport(type);
    Era::x[2] = setting >= 0 ? setting : (NativeTeleporter(type) ? 1 : 0);
    Era::x[3] = setting;
}

// !!FU(MSA_SetUnitTeleportFx):P(creature, -1 = all others)/^departure DEF^/^arrival DEF^/^departure wav^/
//                          ^arrival wav^/(position 0..3 as MV_BattleErm's MVB_StackDefPlay)/(ms per frame, 0 = 100);
//   0 instead of a name = none
// Only for teleports this plugin makes (MSA_SetStackTeleport/MSA_SetUnitTeleport = 1).
void __stdcall OnSetUnitTeleportFx(Era::TEvent *)
{
    const auto text = [](INT32 arg) {
        const char *s = ErmString(arg);
        return std::string(s ? s : "");
    };
    TeleportFx fx;
    fx.departDef = text(Era::x[2]);
    fx.arriveDef = text(Era::x[3]);
    fx.departWav = text(Era::x[4]);
    fx.arriveWav = text(Era::x[5]);
    fx.position = Clamp(Era::x[6], 0, 3);
    fx.delay = Era::x[7] > 0 ? Era::x[7] : 0;
    const INT32 type = Era::x[1] < 0 ? -1 : Era::x[1];
    if (fx.departDef.empty() && fx.arriveDef.empty() && fx.departWav.empty() && fx.arriveWav.empty())
        teleportFx.erase(type);
    else
        teleportFx[type] = fx;
}

void ResetStacks()
{
    for (INT32 i = 0; i < STACK_IDS; ++i)
        stackTeleport[i] = -1;
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetStacks();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetStacks();
}
} // namespace

void ResetTeleportBattle()
{
    ResetStacks();
}

void ResetTeleportGame()
{
    ResetStacks();
    typeTeleport.clear();
    teleportFx.clear();
}

void RegisterTeleport()
{
    ResetStacks();
    Era::RegisterHandler(OnSetUnitTeleport, "MSA_SetUnitTeleport");
    Era::RegisterHandler(OnGetUnitTeleport, "MSA_GetUnitTeleport");
    Era::RegisterHandler(OnSetStackTeleport, "MSA_SetStackTeleport");
    Era::RegisterHandler(OnGetStackTeleport, "MSA_GetStackTeleport");
    Era::RegisterHandler(OnSetUnitTeleportFx, "MSA_SetUnitTeleportFx");
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void InstallTeleportHooks(PatcherInstance *pi)
{
    Log("Teleport:");
    // A devil test is either the game's "cmp eax,36h/37h" or WoG's call to IsDevil1 (E8).
    const auto devilTest = [](const char *name, UINT address, const char *original) {
        const bool ok = CodeMatches(address, original) || ByteAt(address) == 0xE8;
        Log("  %-24s 0x%06X  %s  %s%s", name, address, CodeBytes(address, 10).c_str(),
            ok ? "original or WoG's devil test" : "CHANGED by another mod: not hooked", JumpsIn(address, 10).c_str());
        return ok;
    };
    // All three places or none.
    if (HookSwitch("teleport") && SiteReady("move kind", MOVE_KIND, "8B 8E 84 00 00 00", true) &
                                      devilTest("reach A", REACH_A, "83 F8 37") & devilTest("reach B", REACH_B, "83 F8 36"))
    {
        if (LoHookAt(pi, "reach A", REACH_A, HookReachA) && LoHookAt(pi, "reach B", REACH_B, HookReachB) &&
            LoHookAt(pi, "move kind", MOVE_KIND, HookMoveKind))
            hookBits |= HOOK_TELEPORT;
    }
    LogGroup("teleport", HOOK_TELEPORT);
}
} // namespace msa
