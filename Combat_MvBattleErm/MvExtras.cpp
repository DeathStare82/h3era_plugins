// More battle rules for ERM: teleport like Devils, luck in OnStackToStackDamage, status bar hint from !?MR2,
// resurrection of any stack.
#include "MvCore.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace mvb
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
        ShowError("MVB teleport effect", "DEF not found", defName.c_str());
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

// !!FU(MVB_SetTeleport):P(stack)/(1 = teleports, 0 = does not (Devils too), -1 = as its creature type);
void __stdcall OnSetTeleport(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id >= 0 && id < STACK_IDS)
        stackTeleport[id] = INT8(Clamp(Era::x[2], -1, 1));
}

// !!FU(MVB_GetTeleport):P(stack)/?(1 = teleports now, 0 = does not);
void __stdcall OnGetTeleport(Era::TEvent *)
{
    H3CombatCreature *stack = StackById(Combat(), Era::x[1]);
    Era::x[2] = stack ? TeleportEffective(stack) : 0;
}

// !!FU(MVB_SetTeleportType):P(creature type)/(1 = teleports, 0 = does not, -1 = as the game: only Devils);
void __stdcall OnSetTeleportType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (type < 0 || type >= MAX_CREATURE_TYPES)
        return;
    if (INT32(typeTeleport.size()) <= type)
        typeTeleport.resize(type + 1, -1);
    typeTeleport[type] = INT8(Clamp(Era::x[2], -1, 1));
}

// !!FU(MVB_GetTeleportType):P(creature type)/?(1/0 in effect)/?(setting: -1 as the game, 0, 1);
void __stdcall OnGetTeleportType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    const INT32 setting = TypeTeleport(type);
    Era::x[2] = setting >= 0 ? setting : (NativeTeleporter(type) ? 1 : 0);
    Era::x[3] = setting;
}

// !!FU(MVB_SetTeleportFx):P(creature type, -1 = all others)/^departure DEF^/^arrival DEF^/^departure wav^/
//                          ^arrival wav^/(position 0..3 as MVB_StackDefPlay)/(ms per frame, 0 = 100);
//   0 instead of a name = none
// Only for teleports this plugin makes (MVB_SetTeleport/MVB_SetTeleportType = 1).
void __stdcall OnSetTeleportFx(Era::TEvent *)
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

// ------------------------------------------------------------------------------------------------
// Luck: MVB_OnLuckRoll at the roll, damage in OnStackToStackDamage already with luck
// ------------------------------------------------------------------------------------------------
// Every melee strike (0x441330, also retaliations and second strikes) and every shot (0x43F620) first rolls luck:
// only when the side has a hero and luck > 0, RandomRange(1, 24) <= min(luck, 3). A lucky roll sets stack+0x70,
// (24 and 3 are read from the game's code at each roll, so a mod that changed them - another divisor - is followed;
// if the block itself was changed in another way, the game's code rolls and MVB_OnLuckRoll comes right after it,
// at 0x4415DE / 0x43F6F6 where every way out of the block meets)
// plays the sound, writes the log and shows the clover (0x441560..0x4415D3, 0x43F67E..0x43F6F1). All of this
// happens before the attack animation; the damage (0x443C60, with ERA's OnStackToStackDamage at its end) comes
// later. The plugin makes that whole block: the same roll, then MVB_OnLuckRoll may change it, then the effects.
// In the damage the game adds the base damage again for luck (0x4430A3). In the plugin's luck mode that bonus is
// taken out and the final multiplier is doubled instead (0x443D8D), before ERA reads the damage for the event.
// Bad luck (not in the game at all: luck <= 0 is never rolled) is the same roll with -luck; it halves the final
// multiplier. MVB_OnLuckRoll: x1 attacker, x2 aimed stack, x3 = 1 / -1 / 0 (luck, bad luck, none),
// x4 = 1: x5 % instead of the default (luck * (1 + x5/100), bad luck / (1 + x5/100); this roll only), x6 shot,
// x7 = which stacks hit by this strike get it (0 as the game: Hydra all, breath and area shots one; 1 all;
// 2 only the stack in x8), x9 luck, x10 chance, x11 roll, x12 divisor.
constexpr UINT MELEE_LUCK = 0x44150F;     // "mov [esi+70h],edi; call 43FE60": esi = attacker, [ebp+8] = target
constexpr UINT MELEE_LUCK_END = 0x4415D8; // after the block: "mov ebx,[699420h]" (edi is 0 already)
constexpr UINT SHOT_LUCK = 0x43F62D;      // "mov [esi+70h],ebx; call 43FE60": esi = shooter, [ebp+8] = target
constexpr UINT SHOT_LUCK_END = 0x43F6F6;  // after the block (ebx is 0 already)
constexpr UINT MELEE_LUCK_AFTER = 0x4415DE; // "mov edx,[esi+84h]": every way out of the melee block meets here
constexpr UINT SHOT_LUCK_AFTER = 0x43F6F6;  // "mov edi,[ebp+8]; mov ecx,esi": the same for shots
constexpr UINT HERO_SIDE = 0x43FE60;      // thiscall (stack) -> side whose hero decides (0x441512)
constexpr UINT CALC_DAMAGE = 0x443C60;
constexpr UINT LUCK_DOUBLE = 0x443D8D;    // "fild [ebp+8]": damage so far * multiplier [ebp-8] comes next
constexpr UINT CREATURE_NAME = 0x43FE20;  // fastcall (type, count) -> name (singular/plural)
constexpr UINT ADD_LOG_TEXT = 0x4729D0;   // (combat dialog, text, BOOL8 log, BOOL8 force)
constexpr UINT PLAY_MAGIC_ANIM = 0x4963C0; // (combat, animation, stack, delay, show hit)
constexpr INT32 LUCK_ANIMATION = 18;      // 0x4415D1
constexpr INT32 LUCK_TEXT_OFFSET = 0xB8;  // GENRLTXT entry used at 0x44159A

struct LuckCode
{
    UINT block;          // checked against pattern at every roll
    const char *pattern; // ?? = constants that may differ
    UINT capCompare;     // cmp eax, imm8: luck above it ...
    UINT capValue;       // ... counts as this (imm32)
    UINT rollMax;        // mov edx, imm32 (the divisor)
    UINT rollMin;        // mov ecx, imm32
    UINT rollCall;       // call RandomRange
};
const LuckCode MELEE_LUCK_CODE = {
    0x441517,
    "8B 1D 20 94 69 00 39 BC 83 CC 53 00 00 0F 84 B4 00 00 00 8B 86 EC 04 00 00 3B C7 0F 8E A6 00 00 00 "
    "83 F8 ?? 89 45 E0 C7 45 DC ?? ?? ?? ?? 8D 5D DC 7F 03 8D 5D E0 BA ?? ?? ?? ?? B9 ?? ?? ?? ?? "
    "E8 ?? ?? ?? ?? 3B 03 7F 78",
    0x44153A, 0x441541, 0x44154E, 0x441553, 0x441557};
const LuckCode SHOT_LUCK_CODE = {
    0x43F635,
    "8B 0D 20 94 69 00 39 9C 81 CC 53 00 00 0F 84 AE 00 00 00 8B 86 EC 04 00 00 3B C3 0F 8E A0 00 00 00 "
    "83 F8 ?? 89 45 F0 C7 45 EC ?? ?? ?? ?? 8D 7D EC 7F 03 8D 7D F0 BA ?? ?? ?? ?? B9 ?? ?? ?? ?? "
    "E8 ?? ?? ?? ?? 3B 07 7F 78",
    0x43F658, 0x43F65F, 0x43F66C, 0x43F671, 0x43F675};

INT32 Imm32(UINT address)
{
    return *reinterpret_cast<const INT32 *>(address);
}

INT32 Imm8(UINT address)
{
    return *reinterpret_cast<const INT8 *>(address);
}

UINT32 rollFallbacks = 0; // MVB_Debug: 1 melee luck, 2 shot luck, 4 good morale, 8 bad morale ran the game's own code

bool luckDoublesDamage = true; // MVB_LuckMode
bool luckDoubleHooked = false; // without 0x443D8D the game's own luck bonus has to stay
struct DamageFrame
{
    H3CombatCreature *attacker;
    INT32 luck;    // 1 luck, -1 bad luck, 0 none, for this one target
    double factor; // put into the last multiplier at 0x443D8D (1 = nothing)
};
std::vector<DamageFrame> damageFrames;

// The last roll, for the damage of the strike/shot that follows it (one roll, possibly several stacks hit).
// stack+0x70 keeps the game's own answer: it is cleared after the first stack is damaged, except for
// attacks on all sides (0x441744, 0x43FD45; the Hydra's 0x440030 keeps it).
struct StrikeLuck
{
    H3CombatCreature *attacker = nullptr;
    INT32 result = 0; // 1, -1, 0
    INT32 scope = 0;  // 0 = as the game, 1 = every stack hit, 2 = only stack `one`
    INT32 one = -1;
    bool custom = false; // MVB_OnLuckRoll x4 = 1: x5 decides the change, for this roll only
    INT32 percent = 100; // luck: damage * (1 + percent/100), bad luck: damage / (1 + percent/100)
};
constexpr INT32 LUCK_PERCENT_MAX = 10000;
StrikeLuck strike;
// The plugin rolled this strike itself (RollLuck); the hook after the block only clears this.
bool luckRolledByPlugin = false;

// Bad luck, which the game never rolls (0x441532 "jle": luck <= 0 does nothing): same rule as luck with -luck,
// halves the damage. Its effects are not in the game, so they can be set.
bool badLuckEnabled = true;
std::string badLuckText = "Bad luck befalls the %s.";
std::string badLuckWav = "BadLuck.wav";
INT32 badLuckAnimation = 48; // MagicAni 48: Misfortune
INT32 badLuckDelay = 0;      // ms per frame, 0 = 100 as the game's clover

bool DoublingLuck()
{
    return luckDoublesDamage && luckDoubleHooked;
}

void ShowLuckEffects(H3CombatManager *combat, H3CombatCreature *attacker)
{
    if (!combat || THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat) || !Field<void *>(combat, cm::DLG))
        return;
    PlaySoundName("goodluck.82m"); // as 0x441576
    const UINT texts = *reinterpret_cast<UINT *>(*reinterpret_cast<UINT *>(0x6A5DC4) + 0x20);
    const char *format = *reinterpret_cast<const char **>(texts + LUCK_TEXT_OFFSET);
    const char *name = FASTCALL_2(const char *, CREATURE_NAME, Field<INT32>(attacker, st::TYPE),
                                  Field<INT32>(attacker, st::COUNT));
    if (format && name)
    {
        char text[512];
        _snprintf_s(text, sizeof(text), _TRUNCATE, format, name);
        THISCALL_4(void, ADD_LOG_TEXT, Field<void *>(combat, cm::DLG), text, 1, 0);
    }
    if (CanAnimate(combat) && !AnimationRunning())
        THISCALL_5(void, PLAY_MAGIC_ANIM, combat, LUCK_ANIMATION, attacker, 100, 0);
}

// %s -> name, nothing else is read from the text (it comes from a script)
std::string WithName(const std::string &format, const char *name)
{
    std::string text;
    for (size_t i = 0; i < format.size(); ++i)
    {
        if (format[i] == '%' && i + 1 < format.size() && format[i + 1] == 's')
        {
            text += name ? name : "";
            ++i;
        }
        else
            text += format[i];
    }
    return text;
}

void ShowBadLuckEffects(H3CombatManager *combat, H3CombatCreature *attacker)
{
    if (!combat || THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat) || !Field<void *>(combat, cm::DLG))
        return;
    PlaySoundName(badLuckWav.c_str());
    if (!badLuckText.empty())
    {
        const char *name = FASTCALL_2(const char *, CREATURE_NAME, Field<INT32>(attacker, st::TYPE),
                                      Field<INT32>(attacker, st::COUNT));
        const std::string text = WithName(badLuckText, name);
        THISCALL_4(void, ADD_LOG_TEXT, Field<void *>(combat, cm::DLG), text.c_str(), 1, 0);
    }
    if (badLuckAnimation >= 0 && CanAnimate(combat) && !AnimationRunning())
        THISCALL_5(void, PLAY_MAGIC_ANIM, combat, badLuckAnimation, attacker, badLuckDelay > 0 ? badLuckDelay : 100,
                   0); // 0x4963C0: without the hit animation the third value is the delay per frame
}

// false: the block is not the game's any more; let it run.
bool RollLuck(const LuckCode &code, H3CombatCreature *attacker, H3CombatCreature *target, bool shot)
{
    if (!CodeMatches(code.block, code.pattern) || !IsCallTo(code.rollCall, fn::RANDOM_RANGE))
    {
        rollFallbacks |= shot ? 2 : 1;
        strike = StrikeLuck();
        return false;
    }
    H3CombatManager *combat = H3CombatManager::Get();
    const INT32 side = THISCALL_1(INT32, HERO_SIDE, attacker);
    const bool hasHero = side >= 0 && side <= 1 && Field<void *>(combat, cm::HERO + side * 4) != nullptr;
    const INT32 luck = Field<INT32>(attacker, st::LUCK);
    const INT32 divisor = Imm32(code.rollMax);
    const INT32 id = StackId(attacker);
    const INT32 targetId = target ? StackId(target) : -1;
    const auto cap = [&code](INT32 value) { return value > Imm8(code.capCompare) ? Imm32(code.capValue) : value; };
    INT32 chance = 0;
    INT32 roll = 0;
    INT32 result = 0;
    if (hasHero && luck > 0)
    {
        chance = cap(luck);
        roll = BattleRandom(Imm32(code.rollMin), divisor, RandomParam(id, RANDOM_LUCK));
        result = roll <= chance ? 1 : 0;
    }
    else if (hasHero && luck < 0 && badLuckEnabled)
    {
        chance = cap(-luck);
        roll = BattleRandom(Imm32(code.rollMin), divisor, RandomParam(id, RANDOM_BAD_LUCK));
        result = roll <= chance ? -1 : 0;
    }
    StrikeLuck rolled; // a new roll: the scope and the x4/x5 change start again from the defaults
    rolled.attacker = attacker;
    rolled.one = targetId;
    INT32 args[13] = {id,  targetId, result, 0, 100, shot ? 1 : 0, 0, targetId, luck, chance, roll,
                      divisor, 0};
    INT32 results[16];
    if (CallErmFunction("MVB_OnLuckRoll", args, 13, results))
    {
        result = results[2] > 0 ? 1 : results[2] < 0 ? -1 : 0;
        rolled.custom = results[3] == 1;
        rolled.percent = Clamp(results[4], 0, LUCK_PERCENT_MAX);
        rolled.scope = results[6] == 1 || results[6] == 2 ? results[6] : 0;
        rolled.one = results[7];
    }
    rolled.result = result;
    strike = rolled;
    Field<INT32>(attacker, st::LUCKY) = result; // the game only looks at > 0
    if (result > 0)
        ShowLuckEffects(combat, attacker);
    else if (result < 0)
        ShowBadLuckEffects(combat, attacker);
    luckRolledByPlugin = true; // the block is skipped; the hook after it must not ask again
    return true;
}

// After the game's own roll (its block is not the known one): MVB_OnLuckRoll can still change the result.
// The game's roll and chance are unknown here (x11 = 0); bad luck is rolled by the plugin with the numbers of the
// block when it can still read them, else 24 and 3. Effects the game already showed cannot be taken back.
void LuckAfterGame(const LuckCode &code, H3CombatCreature *attacker, H3CombatCreature *target, bool shot)
{
    if (luckRolledByPlugin)
    {
        luckRolledByPlugin = false;
        return;
    }
    H3CombatManager *combat = H3CombatManager::Get();
    if (!combat || !attacker)
        return;
    const bool known = CodeMatches(code.block, code.pattern);
    const INT32 divisor = known ? Imm32(code.rollMax) : 24;
    const INT32 rollMin = known ? Imm32(code.rollMin) : 1;
    const auto cap = [&code, known](INT32 value) {
        const INT32 compare = known ? Imm8(code.capCompare) : 3;
        return value > compare ? (known ? Imm32(code.capValue) : 3) : value;
    };
    const INT32 side = THISCALL_1(INT32, HERO_SIDE, attacker);
    const bool hasHero = side >= 0 && side <= 1 && Field<void *>(combat, cm::HERO + side * 4) != nullptr;
    const INT32 luck = Field<INT32>(attacker, st::LUCK);
    const INT32 id = StackId(attacker);
    const INT32 targetId = target ? StackId(target) : -1;
    const INT32 gameResult = Field<INT32>(attacker, st::LUCKY) > 0 ? 1 : 0;
    INT32 result = gameResult;
    INT32 chance = hasHero && luck > 0 ? cap(luck) : 0;
    INT32 roll = 0;
    if (!result && hasHero && luck < 0 && badLuckEnabled)
    {
        chance = cap(-luck);
        roll = BattleRandom(rollMin, divisor, RandomParam(id, RANDOM_BAD_LUCK));
        result = roll <= chance ? -1 : 0;
    }
    StrikeLuck rolled;
    rolled.attacker = attacker;
    rolled.one = targetId;
    INT32 args[13] = {id,  targetId, result, 0, 100, shot ? 1 : 0, 0, targetId, luck, chance, roll,
                      divisor, 1};
    INT32 results[16];
    if (CallErmFunction("MVB_OnLuckRoll", args, 13, results))
    {
        result = results[2] > 0 ? 1 : results[2] < 0 ? -1 : 0;
        rolled.custom = results[3] == 1;
        rolled.percent = Clamp(results[4], 0, LUCK_PERCENT_MAX);
        rolled.scope = results[6] == 1 || results[6] == 2 ? results[6] : 0;
        rolled.one = results[7];
    }
    rolled.result = result;
    strike = rolled;
    Field<INT32>(attacker, st::LUCKY) = result;
    if (result > 0 && !gameResult)
        ShowLuckEffects(combat, attacker);
    else if (result < 0)
        ShowBadLuckEffects(combat, attacker);
}

int __stdcall HookMeleeLuckAfter(LoHook *, HookContext *c)
{
    LuckAfterGame(MELEE_LUCK_CODE, reinterpret_cast<H3CombatCreature *>(c->esi),
                  *reinterpret_cast<H3CombatCreature **>(c->ebp + 8), false);
    return EXEC_DEFAULT;
}

int __stdcall HookShotLuckAfter(LoHook *, HookContext *c)
{
    LuckAfterGame(SHOT_LUCK_CODE, reinterpret_cast<H3CombatCreature *>(c->esi),
                  *reinterpret_cast<H3CombatCreature **>(c->ebp + 8), true);
    return EXEC_DEFAULT;
}

int __stdcall HookMeleeLuck(LoHook *, HookContext *c)
{
    if (!RollLuck(MELEE_LUCK_CODE, reinterpret_cast<H3CombatCreature *>(c->esi),
                  *reinterpret_cast<H3CombatCreature **>(c->ebp + 8), false))
        return EXEC_DEFAULT;
    c->return_address = MELEE_LUCK_END;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookShotLuck(LoHook *, HookContext *c)
{
    if (!RollLuck(SHOT_LUCK_CODE, reinterpret_cast<H3CombatCreature *>(c->esi),
                  *reinterpret_cast<H3CombatCreature **>(c->ebp + 8), true))
        return EXEC_DEFAULT;
    c->return_address = SHOT_LUCK_END;
    return NO_EXEC_DEFAULT;
}

INT32 __stdcall HookCalcDamage(HiHook *h, H3CombatCreature *attacker, H3CombatCreature *defender, INT32 base,
                               INT32 distant, INT32 estimate, INT32 distance, INT32 *killed)
{
    if (!attacker || !defender)
        return THISCALL_7(INT32, h->GetDefaultFunc(), attacker, defender, base, distant, estimate, distance, killed);
    const INT32 rolled = Field<INT32>(attacker, st::LUCKY);
    // As the game would have it for this target; estimates (cursor hint, AI) never have luck.
    INT32 luck = estimate ? 0 : rolled > 0 ? 1 : rolled < 0 ? -1 : 0;
    const bool ours = !estimate && strike.attacker == attacker;
    if (ours)
    {
        if (strike.scope == 1)
            luck = strike.result;
        else if (strike.scope == 2)
            luck = StackId(defender) == strike.one ? strike.result : 0;
    }
    double factor = 1.0;
    bool gameBonus = false; // the game's own +100% base damage (0x4430A3)
    if (luck > 0)
    {
        if (ours && strike.custom && luckDoubleHooked)
            factor = 1.0 + strike.percent / 100.0;
        else if (DoublingLuck())
            factor = 2.0;
        else
            gameBonus = true;
    }
    else if (luck < 0)
        factor = ours && strike.custom ? 1.0 / (1.0 + strike.percent / 100.0) : 0.5;
    damageFrames.push_back({attacker, luck, factor});
    Field<INT32>(attacker, st::LUCKY) = gameBonus ? 1 : 0;
    const INT32 damage =
        THISCALL_7(INT32, h->GetDefaultFunc(), attacker, defender, base, distant, estimate, distance, killed);
    damageFrames.pop_back();
    Field<INT32>(attacker, st::LUCKY) = rolled;
    return damage;
}

// 0x443D8D: [ebp+8] = damage after the first reductions, [ebp-8] = the last multiplier (double).
int __stdcall HookLuckDouble(LoHook *, HookContext *c)
{
    if (!damageFrames.empty() && damageFrames.back().factor != 1.0)
        *reinterpret_cast<double *>(c->ebp - 8) *= damageFrames.back().factor;
    return EXEC_DEFAULT;
}

// Plugin handlers of an ERA event run before its ERM triggers, so x10 is there for the scripts.
void __stdcall OnStackToStackDamage(Era::TEvent *)
{
    if (!damageFrames.empty())
        Era::x[10] = Era::x[9] ? 0 : damageFrames.back().luck; // estimates (x9 = 1) never have luck
}

// !!FU(MVB_BadLuck):P(1 = bad luck is rolled (default), 0 = not, as in the game); P?y1 gives the setting
void __stdcall OnBadLuck(Era::TEvent *)
{
    if (Era::x[1] == 0 || Era::x[1] == 1)
        badLuckEnabled = Era::x[1] == 1;
    Era::x[1] = badLuckEnabled ? 1 : 0;
}

// !!FU(MVB_SetBadLuckFx):P^battle log text, %s = creature name^/^wav^/(spell animation number, -1 = none)/
//                         (ms per frame, 0 = 100);   0 instead of a text = none
void __stdcall OnSetBadLuckFx(Era::TEvent *)
{
    const char *text = ErmString(Era::x[1]);
    const char *wav = ErmString(Era::x[2]);
    badLuckText = text ? text : "";
    badLuckWav = wav ? wav : "";
    badLuckAnimation = Era::x[3] < 0 ? -1 : Era::x[3];
    badLuckDelay = Era::x[4] > 0 ? Era::x[4] : 0;
}

// !!FU(MVB_LuckMode):P(1 = luck doubles the whole damage (default), 0 = the game's luck: +100% base damage);
//                    P?y1 gives the current mode
void __stdcall OnLuckMode(Era::TEvent *)
{
    const INT32 mode = Era::x[1];
    if (mode == 0 || mode == 1)
        luckDoublesDamage = mode == 1;
    Era::x[1] = luckDoublesDamage ? 1 : 0;
}

// ------------------------------------------------------------------------------------------------
// Morale: MVB_OnGoodMorale after an action, MVB_OnBadMorale when a stack gets its turn
// ------------------------------------------------------------------------------------------------
// 0x464500 (combat, side, index) is called by the action code after moving, attacking, shooting, a creature
// spell and the catapult (0x478AFD, 0x47843A, 0x478BEC, 0x478CD9, 0x479454; not after defending, waiting, the
// first aid tent or a hero's spell). No morale in tactics, for a stack that defended (0x8000000) or already had
// good morale this round (0x1000000); else RandomRange(1, 24) <= morale (morale limited to -3..3). Good morale
// sets 0x1000000, clears "done" (0x4000000) and shows the effects (0x4645C0); undead and others simply have
// morale 0. 0x464720 (combat, side, index) is called when a stack is about to get its turn (0x464E63): bad morale
// when RandomRange(1, 12) <= -morale, but a computer side escapes it when another RandomRange(1, 4) gives 1;
// then the stack is "done" for the round and the effects are shown (0x4647DE).
// The numbers (24, 12, 4, -3..3) are read from the game's code at each check, as for luck.
constexpr UINT GOOD_MORALE_CHECK = 0x464545; // "mov al,[esi+13D68h]": esi = combat, edi = stack
constexpr UINT GOOD_MORALE_YES = 0x4645C0;
constexpr UINT GOOD_MORALE_NO = 0x464708;
constexpr UINT BAD_MORALE_CHECK = 0x464773;  // "mov eax,[esi+eax*8+59B4h]" (morale): ebx = side, esi = combat, edi = stack
constexpr UINT BAD_MORALE_YES = 0x4647DE;    // returns 1
constexpr UINT BAD_MORALE_NO = 0x464910;     // returns 0
constexpr UINT SIDE_IS_HUMAN = 0x54A4;       // combat + side: BOOL8 (0x4647BB)
constexpr UINT ALIVE_FLAG = 0x10;

const char *const GOOD_MORALE_PATTERN = // from 0x46454B, after the hook
    "84 C0 0F 85 B5 01 00 00 8B 87 84 00 00 00 8B C8 C1 E9 1B F6 C1 01 0F 85 A1 01 00 00 C1 E8 18 A8 01 "
    "0F 85 96 01 00 00 8B 47 4C 85 C0 0F 84 8B 01 00 00 8B 87 E8 04 00 00 C7 45 0C ?? ?? ?? ?? 83 F8 ?? "
    "89 45 FC C7 45 08 ?? ?? ?? ?? 7D 05 8D 5D 08 EB 0B 83 F8 ?? 8D 5D 0C 7F 03 8D 5D FC BA ?? ?? ?? ?? "
    "B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 3B 03 0F 8F 48 01 00 00";
const char *const BAD_MORALE_PRE_PATTERN = "C7 45 FC ?? ?? ?? ?? 2B C3 C7 45 0C ?? ?? ?? ??"; // 0x464748
const char *const BAD_MORALE_PATTERN = // from 0x46477A, after the hook
    "83 F8 ?? 89 45 F8 7D 08 8D 4D 0C 89 4D 08 EB 13 83 F8 ?? 7E 08 8D 55 FC 89 55 08 EB 06 8D 45 F8 "
    "89 45 08 BA ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 4D 08 8B 11 F7 DA 3B C2 0F 8F 55 01 00 00 "
    "8A 84 33 A4 54 00 00 84 C0 75 18 BA ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 F8 ?? 0F 84 32 01 00 00";

// The game's limits: below lowCompare -> lowValue, above highCompare -> highValue.
INT32 ClampMorale(INT32 morale, INT32 lowCompare, INT32 lowValue, INT32 highCompare, INT32 highValue)
{
    return morale < lowCompare ? lowValue : morale > highCompare ? highValue : morale;
}

// 1 = morale means nothing to this creature (undead, not alive, war machine, "no morale")
INT32 MoraleImmune(UINT32 flags)
{
    return (!(flags & ALIVE_FLAG) || (flags & (flag::UNDEAD | flag::NO_MORALE | flag::SIEGE_WEAPON))) ? 1 : 0;
}

int __stdcall HookGoodMorale(LoHook *, HookContext *c)
{
    if (!ErmFunctionExists("MVB_OnGoodMorale"))
        return EXEC_DEFAULT;
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->esi);
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->edi);
    if (Field<UINT8>(combat, cm::TACTICS) || Field<INT32>(stack, st::COUNT) <= 0)
        return EXEC_DEFAULT; // the game says no; nothing to ask
    if (!CodeMatches(0x46454B, GOOD_MORALE_PATTERN) || !IsCallTo(0x4645B3, fn::RANDOM_RANGE))
    {
        rollFallbacks |= 4;
        return EXEC_DEFAULT;
    }
    const UINT32 flags = Field<UINT32>(stack, st::FLAGS);
    const INT32 blocked = ((flags & flag::HAD_MORALE) ? 1 : 0) | ((flags & flag::DEFENDING) ? 2 : 0);
    const INT32 morale = Field<INT32>(stack, st::MORALE);
    const INT32 chance =
        ClampMorale(morale, Imm8(0x46458C), Imm32(0x464593), Imm8(0x4645A0), Imm32(0x464586));
    const INT32 divisor = Imm32(0x4645AA);
    const INT32 id = StackId(stack);
    INT32 roll = 0;
    bool good = false;
    if (!blocked)
    {
        roll = BattleRandom(Imm32(0x4645AF), divisor, RandomParam(id, RANDOM_GOOD_MORALE));
        good = roll <= chance;
    }
    INT32 args[9] = {id, good ? 1 : 0, morale, (std::max)(chance, 0), roll, blocked, MoraleImmune(flags),
                     Field<INT32>(combat, cm::ACTION), divisor};
    INT32 results[16];
    if (CallErmFunction("MVB_OnGoodMorale", args, 9, results))
        good = results[1] != 0;
    c->return_address = good ? GOOD_MORALE_YES : GOOD_MORALE_NO;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookBadMorale(LoHook *, HookContext *c)
{
    if (!ErmFunctionExists("MVB_OnBadMorale"))
        return EXEC_DEFAULT;
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->esi);
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->edi);
    if (!CodeMatches(0x464748, BAD_MORALE_PRE_PATTERN) || !CodeMatches(0x46477A, BAD_MORALE_PATTERN) ||
        !IsCallTo(0x4647A7, fn::RANDOM_RANGE) || !IsCallTo(0x4647D0, fn::RANDOM_RANGE))
    {
        rollFallbacks |= 8;
        return EXEC_DEFAULT;
    }
    const INT32 side = INT32(c->ebx);
    const INT32 morale = Field<INT32>(stack, st::MORALE);
    const INT32 chance =
        -ClampMorale(morale, Imm8(0x46477C), Imm32(0x464754), Imm8(0x46478C), Imm32(0x46474B));
    const INT32 divisor = Imm32(0x46479E);
    const INT32 id = StackId(stack);
    const INT32 roll = BattleRandom(Imm32(0x4647A3), divisor, RandomParam(id, RANDOM_BAD_MORALE));
    bool bad = roll <= chance;
    INT32 escape = 0;
    if (bad && side >= 0 && side <= 1 && !Field<UINT8>(combat, SIDE_IS_HUMAN + side))
    {
        escape = BattleRandom(Imm32(0x4647CC), Imm32(0x4647C7), RandomParam(id, RANDOM_BAD_MORALE_AI));
        bad = escape != Imm8(0x4647D7);
    }
    INT32 args[8] = {id, bad ? 1 : 0, morale, (std::max)(chance, 0), roll, escape,
                     MoraleImmune(Field<UINT32>(stack, st::FLAGS)), divisor};
    INT32 results[16];
    if (CallErmFunction("MVB_OnBadMorale", args, 8, results))
        bad = results[1] != 0;
    c->return_address = bad ? BAD_MORALE_YES : BAD_MORALE_NO;
    return NO_EXEC_DEFAULT;
}

// ------------------------------------------------------------------------------------------------
// Status bar hint written by !!MM:M inside !?MR2
// ------------------------------------------------------------------------------------------------
// MM:M writes the text buffer 0x697428 that the hover hint function (0x4923C0) shows at 0x492E3B. !?MR2 runs
// inside the resist chance (0x5A83A0, WoG at 0x5A88F0) while the cursor is worked out, before 0x4923C0 writes
// its own hint into the same buffer, so the MR2 text was always overwritten. A text written there while the
// combat screen handles a player message (0x4746B0) is kept and put into the buffer just before it is shown.
constexpr UINT COMBAT_MESSAGE = 0x4746B0; // (combat, message): the player's input during their turn
constexpr UINT RESIST_CHANCE = 0x5A83A0;  // (combat, spell, side, stack, ...) -> double
constexpr UINT SHOW_HINT = 0x492E3B;      // pushes the text buffer for 0x4729D0
constexpr size_t HINT_MAX = 511;

INT32 messageDepth = 0;
bool hintCaptured = false;
std::string capturedHint;
std::string shownHint; // last text this plugin put on the status bar

INT32 __stdcall HookCombatMessage(HiHook *h, H3CombatManager *combat, void *message)
{
    ++messageDepth;
    const INT32 result = THISCALL_2(INT32, h->GetDefaultFunc(), combat, message);
    --messageDepth;
    if (messageDepth == 0 && hintCaptured)
    {
        // The game did not rebuild its hint this time (same cursor and target): show the script's text itself.
        hintCaptured = false;
        if (capturedHint != shownHint && combat == H3CombatManager::Get() && Field<void *>(combat, cm::DLG) &&
            !THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat))
        {
            shownHint = capturedHint;
            THISCALL_4(void, ADD_LOG_TEXT, Field<void *>(combat, cm::DLG), shownHint.c_str(), 0, 0);
        }
    }
    return result;
}

double __stdcall HookResistChance(HiHook *h, H3CombatManager *combat, INT32 a1, INT32 a2, INT32 a3, INT32 a4, INT32 a5,
                                  INT32 a6)
{
    if (messageDepth <= 0)
        return THISCALL_7(double, h->GetDefaultFunc(), combat, a1, a2, a3, a4, a5, a6);
    // A marker in the first byte shows whether anything (MM:M) wrote the buffer during the call.
    char *buffer = h3_TextBuffer;
    const char first = buffer[0];
    buffer[0] = 1;
    const double chance = THISCALL_7(double, h->GetDefaultFunc(), combat, a1, a2, a3, a4, a5, a6);
    if (buffer[0] != 1)
    {
        capturedHint.assign(buffer, strnlen(buffer, HINT_MAX));
        hintCaptured = true;
    }
    else
        buffer[0] = first;
    return chance;
}

int __stdcall HookShowHint(LoHook *, HookContext *)
{
    if (hintCaptured)
    {
        hintCaptured = false;
        std::memcpy(h3_TextBuffer, capturedHint.c_str(), capturedHint.size() + 1);
        shownHint = capturedHint;
    }
    else
        shownHint.clear();
    return EXEC_DEFAULT;
}

// ------------------------------------------------------------------------------------------------
// Resurrection
// ------------------------------------------------------------------------------------------------
// 0x5A7870 (combat, stack, hit points, temporary) is the game's resurrection (spell, Phoenix rebirth):
// it adds the hit points up to the creature count the stack started with, puts a dead stack back on its hexes,
// writes the battle log and plays the Resurrection spell animation on the stack while a dead stack plays its
// death animation backwards (0x5A7B28). The animation it loads is MagicAni[spell 38 animation]; when the combat
// manager already holds that number with a DEF (0x5A7A56), it uses that DEF, which is how another DEF is shown.
constexpr UINT RESURRECT = 0x5A7870;
// 0x5A7B4F: "push 64h" = 100 ms per frame for its animation loop (0x493FC0 times the combat speed option).
// The hook after it (0x5A7B51) changes that value on the stack while MVB_Resurrect asks for another one.
constexpr UINT RESURRECT_DELAY = 0x5A7B4F;
INT32 resurrectDelay = 0;
constexpr INT32 SPELL_RESURRECTION = 38;
constexpr INT32 GROUP_DEATH = 5;
constexpr UINT OBSTACLE_BLOCKS = 0x2; // H3CombatSquare.obstacleBits: rock, tree... (force field too)

bool CorpseOnHex(H3CombatManager *combat, INT32 hex, INT32 side, INT32 index)
{
    if (hex < 0 || hex >= HEXES)
        return false;
    const H3CombatSquare &square = Square(combat, hex);
    const INT32 count = (std::min)(square.deadStacksNumber, 14);
    for (INT32 i = 0; i < count; ++i)
        if (square.deadStackSide[i] == side && square.deadStackIndex[i] == index)
            return true;
    return false;
}

bool HexFree(H3CombatManager *combat, INT32 hex)
{
    const H3CombatSquare &square = Square(combat, hex);
    return square.stackSide < 0 && !(square.obstacleBits & OBSTACLE_BLOCKS);
}

int __stdcall HookResurrectDelay(LoHook *, HookContext *c)
{
    if (resurrectDelay > 0)
        *reinterpret_cast<INT32 *>(c->esp) = resurrectDelay;
    return EXEC_DEFAULT;
}

// !!FU(MVB_Resurrect):P(stack)/(hit points, -1 = all it started with)/^DEF^/^wav^/(1 = gone after the battle)/
//                     ?(creatures brought back)/(ms per frame, 0 = 100);   DEF / wav 0 = the Resurrection spell's own
void __stdcall OnResurrect(Era::TEvent *)
{
    const char *const name = "MVB_Resurrect";
    const INT32 id = Era::x[1];
    INT32 hitPoints = Era::x[2];
    Era::x[6] = 0;
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    H3CombatCreature *stack = StackById(combat, id);
    if (!stack || id % SIDE_STACKS >= Field<INT32>(combat, cm::STACK_COUNT + (id / SIDE_STACKS) * 4))
    {
        ShowError(name, "no such stack");
        return;
    }
    if (AnimationRunning())
        return;
    const INT32 type = Field<INT32>(stack, st::TYPE);
    if (type >= 145 && type <= 149)
    {
        ShowError(name, "war machines and towers cannot be resurrected");
        return;
    }
    const UINT32 flags = Field<UINT32>(stack, st::FLAGS);
    const INT32 count = Field<INT32>(stack, st::COUNT);
    const INT32 atStart = Field<INT32>(stack, st::COUNT_AT_START);
    const INT32 oneHp = Field<INT32>(stack, st::HIT_POINTS);
    if (hitPoints < 0)
        hitPoints = atStart > 0 && oneHp > 0 && atStart < INT_MAX / oneHp ? atStart * oneHp : INT_MAX / 2;
    if (hitPoints <= 0 || atStart <= 0)
        return;
    const bool dead = count <= 0 || (flags & flag::DEAD);
    if (dead)
    {
        if (flags & (flag::CLONE | flag::REAL_CLONE | flag::SUMMONED))
        {
            ShowError(name, "clones and summoned creatures leave no body");
            return;
        }
        // Its body has to lie on its hexes (0x5A7630 takes it out of their lists) and nobody may stand there.
        const INT32 side = Field<INT32>(stack, st::SIDE), index = Field<INT32>(stack, st::INDEX);
        const INT32 hex = Field<INT32>(stack, st::POSITION);
        const INT32 second = (flags & flag::DOUBLE_WIDE) ? SecondHex(stack) : -1;
        if (!CorpseOnHex(combat, hex, side, index) || (second >= 0 && !CorpseOnHex(combat, second, side, index)))
        {
            ShowError(name, "the stack has no body on the battlefield");
            return;
        }
        if (!HexFree(combat, hex) || (second >= 0 && !HexFree(combat, second)))
            return; // someone stands on the body: the spell cannot reach it either
        // The corpse pose: the last frame of the death animation, which is played backwards.
        const INT32 deathFrames = DefGroupFrames(Field<H3LoadedDef *>(stack, st::DEF), GROUP_DEATH);
        if (deathFrames > 0)
        {
            Field<INT32>(stack, st::ANIM) = GROUP_DEATH;
            Field<INT32>(stack, st::FRAME) = deathFrames - 1;
        }
    }
    else if (count >= atStart && Field<INT32>(stack, st::HEALTH_LOST) <= 0)
        return; // nothing to bring back

    const bool hidden = THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat) != 0;
    const H3Spell &resurrection = H3Spell::Get()[SPELL_RESURRECTION];
    H3LoadedDef *def = nullptr;
    if (Era::x[3] && !hidden)
    {
        def = LoadErmDef(name, Era::x[3]);
        if (!def)
            return;
    }
    if (!hidden)
    {
        const char *wav = Era::x[4] ? ErmString(Era::x[4]) : resurrection.soundName;
        PlaySoundName(wav);
    }
    void *const oldDef = Field<void *>(combat, cm::MAGIC_DEF);
    const INT32 oldId = Field<INT32>(combat, cm::MAGIC_ID);
    if (def)
    {
        Field<void *>(combat, cm::MAGIC_DEF) = def;
        Field<INT32>(combat, cm::MAGIC_ID) = INT32(resurrection.animationIndex);
    }
    resurrectDelay = Era::x[7] > 0 ? Era::x[7] : 0;
    THISCALL_4(void, RESURRECT, combat, stack, hitPoints, Era::x[5] ? 1 : 0);
    resurrectDelay = 0;
    if (def)
    {
        Field<void *>(combat, cm::MAGIC_DEF) = oldDef;
        Field<INT32>(combat, cm::MAGIC_ID) = oldId;
        def->Dereference();
    }
    Era::x[6] = Field<INT32>(stack, st::COUNT) - (count > 0 ? count : 0);
}

// ------------------------------------------------------------------------------------------------
void ResetStacks()
{
    for (INT32 i = 0; i < STACK_IDS; ++i)
        stackTeleport[i] = -1;
    damageFrames.clear();
    strike = StrikeLuck();
    luckRolledByPlugin = false;
    hintCaptured = false;
    shownHint.clear();
}

// A strike's luck must not reach damage outside it.
void __stdcall OnActionEnd(Era::TEvent *)
{
    strike = StrikeLuck();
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

UINT32 RollFallbacks()
{
    return rollFallbacks;
}

void ResetExtraBattle()
{
    ResetStacks();
}

void ResetExtraGame()
{
    ResetStacks();
}

void RegisterExtras()
{
    ResetStacks();
    Era::RegisterHandler(OnSetTeleport, "MVB_SetTeleport");
    Era::RegisterHandler(OnGetTeleport, "MVB_GetTeleport");
    Era::RegisterHandler(OnSetTeleportType, "MVB_SetTeleportType");
    Era::RegisterHandler(OnGetTeleportType, "MVB_GetTeleportType");
    Era::RegisterHandler(OnSetTeleportFx, "MVB_SetTeleportFx");
    Era::RegisterHandler(OnLuckMode, "MVB_LuckMode");
    Era::RegisterHandler(OnBadLuck, "MVB_BadLuck");
    Era::RegisterHandler(OnSetBadLuckFx, "MVB_SetBadLuckFx");
    Era::RegisterHandler(OnActionEnd, "OnBattleActionEnd");
    Era::RegisterHandler(OnResurrect, "MVB_Resurrect");
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void InstallExtraHooks(PatcherInstance *pi)
{
    const auto spliceable = [](UINT address, const char *original) {
        return CodeMatches(address, original) || ByteAt(address) == 0xE9;
    };
    // A devil test is either the game's "cmp eax,36h/37h" or WoG's call to IsDevil1 (E8).
    const auto devilTest = [](UINT address, const char *original) {
        return CodeMatches(address, original) || ByteAt(address) == 0xE8;
    };

    // Teleport: all three places or none.
    if (CodeMatches(MOVE_KIND, "8B 8E 84 00 00 00") && devilTest(REACH_A, "83 F8 37") &&
        devilTest(REACH_B, "83 F8 36"))
    {
        if (pi->WriteLoHook(REACH_A, HookReachA) && pi->WriteLoHook(REACH_B, HookReachB) &&
            pi->WriteLoHook(MOVE_KIND, HookMoveKind))
            hookBits |= HOOK_TELEPORT;
    }

    // Luck in the damage: the wrapper (x10) and the doubling point; the doubling alone decides the luck mode.
    if (spliceable(CALC_DAMAGE, "55 8B EC 83 EC 10") &&
        pi->WriteHiHook(CALC_DAMAGE, SPLICE_, THISCALL_, HookCalcDamage))
    {
        hookBits |= HOOK_LUCK;
        Era::RegisterHandler(OnStackToStackDamage, "OnStackToStackDamage");
        luckDoubleHooked = CodeMatches(LUCK_DOUBLE, "DB 45 08 DD 5D F0") && pi->WriteLoHook(LUCK_DOUBLE, HookLuckDouble);
    }
    // The luck roll: both blocks or none, so melee and shots follow the same rules.
    if (CodeMatches(MELEE_LUCK, "89 7E 70 E8") && CodeMatches(SHOT_LUCK, "89 5E 70 E8") &&
        CallTarget(MELEE_LUCK + 3) == HERO_SIDE && CallTarget(SHOT_LUCK + 3) == HERO_SIDE)
    {
        if (pi->WriteLoHook(MELEE_LUCK, HookMeleeLuck) && pi->WriteLoHook(SHOT_LUCK, HookShotLuck))
            hookBits |= HOOK_LUCK_ROLL;
    }
    // Right after both blocks, for when the game rolls itself (the block or the place above was changed by
    // another mod): MVB_OnLuckRoll is still called then. Both or none.
    if (CodeMatches(MELEE_LUCK_AFTER, "8B 96 84 00 00 00") && CodeMatches(SHOT_LUCK_AFTER, "8B 7D 08 8B CE 57"))
    {
        if (pi->WriteLoHook(MELEE_LUCK_AFTER, HookMeleeLuckAfter) && pi->WriteLoHook(SHOT_LUCK_AFTER, HookShotLuckAfter))
            hookBits |= HOOK_LUCK_AFTER;
    }
    if (CodeMatches(GOOD_MORALE_CHECK, "8A 86 68 3D 01 00") && pi->WriteLoHook(GOOD_MORALE_CHECK, HookGoodMorale))
        hookBits |= HOOK_GOOD_MORALE;
    if (CodeMatches(BAD_MORALE_CHECK, "8B 84 C6 B4 59 00 00") && pi->WriteLoHook(BAD_MORALE_CHECK, HookBadMorale))
        hookBits |= HOOK_BAD_MORALE;

    if (CodeMatches(RESURRECT_DELAY, "6A 64 6A 00 6A 00 6A 01 8B CB") &&
        pi->WriteLoHook(RESURRECT_DELAY + 2, HookResurrectDelay))
        hookBits |= HOOK_RESURRECT_DELAY;

    if (CodeMatches(SHOW_HINT, "8B 4D FC 8B 55 F8") && spliceable(COMBAT_MESSAGE, "55 8B EC 83 EC 60") &&
        spliceable(RESIST_CHANCE, "55 8B EC 83 EC 0C"))
    {
        if (pi->WriteLoHook(SHOW_HINT, HookShowHint) &&
            pi->WriteHiHook(COMBAT_MESSAGE, SPLICE_, THISCALL_, HookCombatMessage) &&
            pi->WriteHiHook(RESIST_CHANCE, SPLICE_, THISCALL_, HookResistChance))
            hookBits |= HOOK_MR2_HINT;
    }
}
} // namespace mvb
