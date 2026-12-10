// In-place breath attack: a stack with the two-hex (breath) attack stays where it is and attacks a stack up to two
// hexes away. Formerly done by the mod's ERM ("Ready to Breath attack in place"); the texts are the same .ert texts,
// now in Lang\mv_stack_actions.json (breath.*).
//
//   next to the attacker            the game's own attack (retaliation as usual), the breath goes on behind it
//   two hexes away in a straight    the game's own attack on the stack in between, so the breath reaches the target
//   line, a stack in between        (the stack in between retaliates if it is an enemy; an ally does not)
//   two hexes away, nothing in      one strike without retaliation on that stack only
//   between (or not in a line)
//
// The two-hex cases are left out of network battles: they set things the other computer does not know about.
#include "pch.h"
#include <cstdlib>
#include <cstring>
#include <utility>

#define o_NetworkGame *(bool *)0x69959C

namespace switcher
{
namespace breath
{
namespace
{
constexpr INT COLUMNS = 17;
constexpr INT HEXES = 187;
constexpr UINT FLAG_NO_RETALIATION = 0x10000;
constexpr INT CURSOR_BREATH = 20; // the creature spell cursor the mod's ERM used for this attack
constexpr INT CURSOR_NONE = 0;

struct Axial
{
    INT q, r;
};

Axial ToAxial(INT hex)
{
    const INT row = hex / COLUMNS, col = hex % COLUMNS;
    return {col - (row + (row & 1)) / 2, row}; // even rows are half a hex to the right
}

INT FromAxial(Axial a)
{
    const INT row = a.r;
    const INT col = a.q + (row + (row & 1)) / 2;
    return row >= 0 && row < 11 && col >= 0 && col < COLUMNS ? row * COLUMNS + col : -1;
}

INT Distance(INT a, INT b)
{
    const Axial x = ToAxial(a), y = ToAxial(b);
    const INT dq = y.q - x.q, dr = y.r - x.r;
    return (std::abs(dq) + std::abs(dr) + std::abs(dq + dr)) / 2;
}

bool Inside(INT hex)
{
    return hex >= 0 && hex < HEXES;
}

// The hexes a stack stands on, the one it faces first.
INT Hexes(const H3CombatCreature *stack, INT out[2])
{
    if (!stack->info.doubleWide)
    {
        out[0] = stack->position;
        return 1;
    }
    out[0] = stack->GetSecondSquare(); // the head: second square is on the side the stack faces
    out[1] = stack->position;
    return 2;
}

H3CombatCreature *LiveStackAt(H3CombatManager *manager, INT hex)
{
    if (!Inside(hex))
        return nullptr;
    H3CombatCreature *stack = manager->squares[hex].GetCreature();
    return stack && stack->numberAlive > 0 ? stack : nullptr;
}

INT StackDistance(const H3CombatCreature *a, const H3CombatCreature *b)
{
    INT ha[2], hb[2];
    const INT na = Hexes(a, ha), nb = Hexes(b, hb);
    INT best = 99;
    for (INT i = 0; i < na; ++i)
        for (INT j = 0; j < nb; ++j)
            best = (std::min)(best, Distance(ha[i], hb[j]));
    return best;
}

// The hex behind "to" seen from "from" (from, to adjacent): where the breath goes on.
INT Behind(INT from, INT to)
{
    const Axial a = ToAxial(from), b = ToAxial(to);
    return FromAxial({2 * b.q - a.q, 2 * b.r - a.r});
}

// Two hexes in a straight line: the one in between, else -1.
INT Between(INT from, INT to)
{
    const Axial a = ToAxial(from), b = ToAxial(to);
    const INT dq = b.q - a.q, dr = b.r - a.r;
    if (Distance(from, to) != 2 || (dq & 1) || (dr & 1))
        return -1;
    return FromAxial({a.q + dq / 2, a.r + dr / 2});
}

bool IsEnemy(const H3CombatCreature *attacker, const H3CombatCreature *stack)
{
    return stack && attacker && stack->side != attacker->side;
}

bool CanRetaliate(const H3CombatCreature *attacker, const H3CombatCreature *defender)
{
    return defender && defender->retaliations > 0 && !(attacker->info.flags & FLAG_NO_RETALIATION);
}

LPCSTR NameOf(const H3CombatCreature *stack)
{
    return stack && stack->info.nameSingular ? stack->info.nameSingular : "";
}

// .ert texts of "The Multiverse - 07. Ability of Creatures"; Korean in the json.
LPCSTR TextChoose()
{
    return Text("breath.choose", "Choose a stack for the breath attack.");
}

// ------------------------------------------------------------------------------------------------ damage estimate
struct Estimate
{
    INT low = 0, high = 0;
    bool single = false; // Bless / Curse: one value
};

bool CallErm(INT functionId, const INT *args, INT count, INT *results)
{
    if (functionId <= 0 || !Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars)
        return false;
    Era::TXVars *argVars = Era::GetArgXVars();
    Era::TXVars *retVars = Era::GetRetXVars();
    if (!argVars || !retVars)
        return false;
    INT *arguments = *argVars;
    INT *returned = *retVars;
    INT savedArguments[16], savedReturned[16];
    memcpy(savedArguments, arguments, sizeof(savedArguments));
    memcpy(savedReturned, returned, sizeof(savedReturned));
    memset(arguments, 0, sizeof(savedArguments));
    for (INT i = 0; i < count && i < 16; ++i)
        arguments[i] = args[i];
    memcpy(returned, arguments, sizeof(savedReturned));
    // ERM commands may use the game's text buffer.
    char text[512];
    strncpy(text, h3_TextBuffer, sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    Era::FireErmEvent(functionId);
    memcpy(results, returned, 16 * sizeof(INT));
    memcpy(arguments, savedArguments, sizeof(savedArguments));
    memcpy(returned, savedReturned, sizeof(savedReturned));
    strcpy(h3_TextBuffer, text);
    return true;
}

Estimate EstimateDamage(H3CombatCreature *attacker, H3CombatCreature *target)
{
    Estimate e;
    const bool blessed = attacker->activeSpellDuration[eSpell::BLESS] > 0 || attacker->activeSpellDuration[eSpell::CURSE] > 0;
    // The mod's own estimate, as its ERM hint did: FU238 (min/max) and FU239 (Bless / Curse), x3 = 0 melee.
    INT args[3] = {attacker->Index(), target->Index(), 0};
    INT results[16] = {};
    // Without such a function x4/x5 stay 0 and the game's estimate is used.
    if (CallErm(238, args, 3, results) && results[4] > 0)
    {
        e.low = (std::max)(0, (std::min)(results[3], results[4]));
        e.high = results[4];
        if (blessed && CallErm(239, args, 3, results) && results[3] > 0)
        {
            e.low = e.high = results[3];
            e.single = true;
        }
        return e;
    }
    // The game's own estimate (0x492F50): base damage of the whole stack, then 0x443C60 against the target.
    INT low = attacker->info.damageLow * attacker->numberAlive;
    INT high = attacker->info.damageHigh * attacker->numberAlive;
    if (blessed)
    {
        low = high = THISCALL_2(INT, 0x442E80, attacker, 1);
        e.single = true;
    }
    e.low = THISCALL_7(INT, 0x443C60, attacker, target, low, 0, 1, 1, 0);
    e.high = THISCALL_7(INT, 0x443C60, attacker, target, high, 0, 1, 1, 0);
    if (e.low > e.high)
        std::swap(e.low, e.high);
    return e;
}

INT Kills(const H3CombatCreature *target, INT damage)
{
    const INT hp = target->info.hitPoints > 0 ? target->info.hitPoints : 1;
    return (std::min)(target->numberAlive, (damage + target->healthLost) / hp);
}

std::string Range(INT low, INT high)
{
    char text[40];
    if (low == high)
        snprintf(text, sizeof(text), "%d", low);
    else
        snprintf(text, sizeof(text), "%d-%d", low, high);
    return text;
}

// ------------------------------------------------------------------------------------------------ pending action
struct Pending
{
    PlanKind kind = PlanKind::NONE;
    H3CombatCreature *attacker = nullptr;
    H3CombatCreature *target = nullptr;
    bool clearNoRetaliation = false; // the flag was set here for an attack through an ally
    bool ownStrike = false;          // the plugin strikes (no ERM executor)
};
Pending pending;

// The mod's ERM still does the AI's in-place breath; when it is there, a human's two-hex strike goes through
// the same ERM code (as it always did), so the mod's special abilities and log lines follow it.
bool ErmExecutorPresent()
{
    return source::ErmFunctionId("Stack_attack_to_Stack") > 0;
}

void Log(H3CombatManager *manager, const std::string &text)
{
    if (!text.empty())
        manager->AddStatusMessage(text.c_str());
}

// Formerly !?FU(Stack_attack_to_Stack) with x3 = 6, x4 = 1: face the target, one strike, turn back.
void OwnStrike(H3CombatManager *manager, H3CombatCreature *attacker, H3CombatCreature *target)
{
    INT ha[2], ht[2];
    const INT na = Hexes(attacker, ha), nt = Hexes(target, ht);
    auto centerX = [](const INT *hexes, INT n) {
        INT sum = 0;
        for (INT i = 0; i < n; ++i)
        {
            const INT row = hexes[i] / COLUMNS;
            sum += (hexes[i] % COLUMNS) * 10 + ((row & 1) ? 0 : 5);
        }
        return sum / n;
    };
    const INT ax = centerX(ha, na), tx = centerX(ht, nt);
    const bool turn = (attacker->side == 0 && ax > tx) || (attacker->side == 1 && ax < tx);
    if (turn)
        THISCALL_2(void, 0x446440, attacker, 1);
    const INT attackerRow = attacker->position / COLUMNS, targetRow = target->position / COLUMNS;
    const INT direction = attackerRow > targetRow ? 0 : attackerRow == targetRow ? 1 : 2;

    const INT countBefore = target->numberAlive;
    const INT hpBefore = target->numberAlive * target->info.hitPoints - target->healthLost;
    char attackerName[64], targetName[64];
    strncpy(attackerName, NameOf(attacker), sizeof(attackerName) - 1);
    attackerName[sizeof(attackerName) - 1] = '\0';
    strncpy(targetName, NameOf(target), sizeof(targetName) - 1);
    targetName[sizeof(targetName) - 1] = '\0';
    const INT attackerCount = attacker->numberAlive;

    THISCALL_3(BOOL8, 0x441330, attacker, target, direction);
    const INT afterMelee = source::ErmFunctionId("WOG_OnAfterMelee");
    if (afterMelee > 0 && Era::ExecErmCmd)
    {
        char command[64];
        snprintf(command, sizeof(command), "FU%d:P%d/%d;", afterMelee, attacker->Index(), target->Index());
        Era::ExecErmCmd(command);
    }
    if (turn && attacker->numberAlive > 0)
        THISCALL_2(void, 0x446440, attacker, 1);

    const INT hpAfter = target->numberAlive > 0 ? target->numberAlive * target->info.hitPoints - target->healthLost : 0;
    ErtValues values;
    values.Set("Y7", attackerCount);
    values.Set("Z-1", attackerName);
    values.Set("Y31", countBefore);
    values.Set("Z-2", targetName);
    values.Set("Y39", (std::max)(0, hpBefore - hpAfter));
    values.Set("Y34", (std::max)(0, countBefore - target->numberAlive));
    Log(manager, FormatErt(Text("breath.log_damage", "%Y7 %Z-1 breathe on %Y31 %Z-2 for %Y39 damage."), values));
    if (countBefore > target->numberAlive)
        Log(manager, FormatErt(Text("breath.log_perish", " %Y34 %Z-2 perish."), values));
}
} // namespace

bool HasAbility(const H3CombatCreature *stack)
{
    return stack && stack->info.extendedAttack && !stack->info.siegeWeapon &&
           !(stack->type >= eCreature::CATAPULT && stack->type <= eCreature::ARROW_TOWER);
}

bool DistantAllowed()
{
    return !o_NetworkGame;
}

Plan PlanFor(H3CombatManager *manager, H3CombatCreature *attacker, INT hex)
{
    Plan plan;
    plan.hex = hex;
    if (!manager || !attacker || !Inside(hex) || hex % COLUMNS == 0 || hex % COLUMNS == COLUMNS - 1)
        return plan;
    H3CombatCreature *target = LiveStackAt(manager, hex);
    if (!target || target == attacker || !IsEnemy(attacker, target))
        return plan;
    plan.target = target;

    INT ha[2], ht[2];
    const INT na = Hexes(attacker, ha);
    const INT nt = Hexes(target, ht);
    // The hovered hex first, so its own line is preferred.
    if (nt == 2 && ht[1] == hex)
        std::swap(ht[0], ht[1]);
    const INT distance = StackDistance(attacker, target);

    if (distance == 1)
    {
        plan.kind = PlanKind::ADJACENT;
        plan.first = target;
        for (INT j = 0; j < nt && plan.firstHex < 0; ++j)
            for (INT i = 0; i < na; ++i)
                if (Distance(ha[i], ht[j]) == 1)
                {
                    plan.firstHex = ht[j];
                    H3CombatCreature *next = LiveStackAt(manager, Behind(ha[i], ht[j]));
                    plan.behind = next && next != target && next != attacker ? next : nullptr;
                    break;
                }
        return plan;
    }
    if (distance != 2 || !DistantAllowed())
        return plan;

    for (INT j = 0; j < nt; ++j)
        for (INT i = 0; i < na; ++i)
        {
            const INT middle = Between(ha[i], ht[j]);
            H3CombatCreature *between = LiveStackAt(manager, middle);
            if (between && between != attacker && between != target)
            {
                plan.kind = PlanKind::THROUGH;
                plan.first = between;
                plan.firstHex = middle;
                plan.behind = target;
                return plan;
            }
        }
    plan.kind = PlanKind::STRIKE;
    return plan;
}

bool AnyTarget(H3CombatManager *manager, H3CombatCreature *attacker)
{
    if (!manager || !attacker)
        return false;
    for (INT hex = 0; hex < HEXES; ++hex)
        if (PlanFor(manager, attacker, hex).kind != PlanKind::NONE)
            return true;
    return false;
}

void ShowHint(H3CombatManager *manager, H3CombatCreature *attacker, INT hex)
{
    if (!manager || !manager->dlg)
        return;
    const Plan plan = PlanFor(manager, attacker, hex);
    std::string text;
    if (plan.kind == PlanKind::NONE)
        text = TextChoose();
    else
    {
        ErtValues v;
        v.Set("Y21", plan.target->numberAlive);
        v.Set("Z-2", NameOf(plan.target));
        LPCSTR noRetaliation = Text("breath.no_retaliation", "{~Lightgreen}No retaliation{~}");
        if (plan.kind == PlanKind::ADJACENT && plan.behind)
        {
            v.Set("Y31", plan.behind->numberAlive);
            v.Set("Z-7", NameOf(plan.behind));
            const std::string retaliation =
                CanRetaliate(attacker, plan.target)
                    ? FormatErt(Text("breath.retaliation_named", "{~Pink}%Y21 %Z-2 may retaliate{~}"), v)
                    : noRetaliation;
            v.Set("z-4", retaliation.c_str());
            text = FormatErt(Text("breath.hit_two", "Breath attack on %Y21 %Z-2 and %Y31 %Z-7. (%z-4)"), v);
        }
        else if (plan.kind == PlanKind::THROUGH)
        {
            v.Set("Y31", plan.first->numberAlive);
            v.Set("Z-7", NameOf(plan.first));
            const std::string retaliation =
                IsEnemy(attacker, plan.first) && CanRetaliate(attacker, plan.first)
                    ? FormatErt(Text("breath.retaliation_between", "{~Pink}%Y31 %Z-7 may retaliate{~}"), v)
                    : noRetaliation;
            v.Set("z-4", retaliation.c_str());
            text = FormatErt(Text("breath.hit_two", "Breath attack on %Y21 %Z-2 and %Y31 %Z-7. (%z-4)"), v);
        }
        else
        {
            // ADJACENT with nothing behind, or STRIKE.
            const Estimate e = EstimateDamage(attacker, plan.target);
            v.Set("Z-6", Range(e.low, e.high).c_str());
            v.Set("Z-5", Range(Kills(plan.target, e.low), Kills(plan.target, e.high)).c_str());
            const bool retaliates = plan.kind == PlanKind::ADJACENT && CanRetaliate(attacker, plan.target);
            v.Set("z-4", retaliates ? Text("breath.retaliation", "{~Pink}may retaliate{~}") : noRetaliation);
            text = FormatErt(
                Text("breath.hit_one", "Breath attack on %Y21 %Z-2. ({~Yellow}damage: %Z-6, kills: %Z-5, %z-4)"), v);
        }
    }
    // The status bar may keep the pointer until it is redrawn: a buffer that stays.
    static char shown[1024];
    strncpy(shown, text.c_str(), sizeof(shown) - 1);
    shown[sizeof(shown) - 1] = '\0';
    THISCALL_4(void, 0x4729D0, manager->dlg, shown, 0, 1);
}

INT CursorFor(H3CombatManager *manager, H3CombatCreature *attacker, INT hex)
{
    return PlanFor(manager, attacker, hex).kind != PlanKind::NONE ? CURSOR_BREATH : CURSOR_NONE;
}

bool IssueAction(H3CombatManager *manager, H3CombatCreature *attacker, INT hex)
{
    const Plan plan = PlanFor(manager, attacker, hex);
    if (plan.kind == PlanKind::NONE)
        return false;
    pending = Pending{};
    pending.kind = plan.kind;
    pending.attacker = attacker;
    pending.target = plan.target;
    // Every in-place attack was a "special attack" for the mod's ERM (reset by its own BG1 / WOG_OnAfterMelee).
    source::SetErmInt("Special Attack", 1);
    manager->actionParameter2 = -1;
    if (plan.kind == PlanKind::STRIKE)
    {
        if (ErmExecutorPresent())
        {
            // Exactly what the old ERM did for this case; its FU(DSP_OnBattleActionEnd) does the strike.
            source::SetErmInt("Type of Breath attack", 2);
            source::SetErmInt("Stack who Breath attack (2)", attacker->Index());
            source::SetErmInt("Destination Stack to Breath attack (2)", plan.target->Index());
            source::SetErmInt("Destination Position to Breath attack", hex);
            manager->action = eCombatAction::WALK; // BG:A2 D0 - the stack cannot move, so its turn passes
            manager->actionParameter = -1;
            manager->actionTarget = 0;
        }
        else
        {
            pending.ownStrike = true;
            manager->action = eCombatAction::NOTHING; // the strike is done just before it
            manager->actionParameter = -1;
            manager->actionTarget = hex;
        }
        return true;
    }
    // The game's own attack from where the stack stands.
    manager->action = eCombatAction::WALK_ATTACK;
    manager->actionTarget = plan.firstHex;
    manager->actionParameter = attacker->position;
    pending.target = plan.first;
    return true;
}

void BeforeAction(H3CombatManager *manager)
{
    if (pending.kind == PlanKind::NONE || !manager || !pending.attacker ||
        pending.attacker != manager->activeStack)
    {
        pending = Pending{};
        return;
    }
    if (pending.kind == PlanKind::THROUGH && manager->action == eCombatAction::WALK_ATTACK && pending.target &&
        !IsEnemy(pending.attacker, pending.target) && !(pending.attacker->info.flags & FLAG_NO_RETALIATION))
    {
        // An ally in between does not strike back (formerly a temporary !!BM:F flag in ERM).
        pending.attacker->info.flags |= FLAG_NO_RETALIATION;
        pending.clearNoRetaliation = true;
    }
    if (pending.kind == PlanKind::STRIKE && pending.ownStrike && manager->action == eCombatAction::NOTHING &&
        pending.target && pending.target->numberAlive > 0)
        OwnStrike(manager, pending.attacker, pending.target);
}

void AfterAction(H3CombatManager *)
{
    if (pending.clearNoRetaliation && pending.attacker)
        pending.attacker->info.flags &= ~FLAG_NO_RETALIATION;
    pending = Pending{};
}

void Reset()
{
    if (pending.clearNoRetaliation && pending.attacker)
        pending.attacker->info.flags &= ~FLAG_NO_RETALIATION;
    pending = Pending{};
}
} // namespace breath
} // namespace switcher
