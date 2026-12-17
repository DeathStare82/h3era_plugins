// ERM functions of Combat_MVStackActions, the action rows they add, the units that do not attack, and Magical's
// magic arrow row. Every function is an ERA handler with the same name: !!FU(MVA_Xxx):P...; calls it directly.
//
//   Unit functions (MVA_...Unit...) last for the whole game session (set them again in every battle, as
//   Combat_MvStackAbility's are, so saved games have them too). Stack functions (MVA_...Stack...) last until the
//   end of the battle; a stack without its own setting follows its unit.
#include "pch.h"
#include <algorithm>
#include <map>

namespace switcher
{
namespace custom
{
namespace
{
constexpr INT STACKS = 42;    // stack id = side * 21 + index, as !!BM numbers them
constexpr INT MAX_ROWS = 16;  // rows per unit and per stack

struct RowState
{
    BOOL enabled = TRUE;
    std::string reason;
};

std::map<INT, std::vector<RowDef>> unitRows;
std::map<INT, INT> unitNoAttack;
std::vector<RowDef> stackRows[STACKS];
std::vector<INT> stackHidden[STACKS]; // unit rows taken from one stack (0 = all of them)
std::map<INT, RowState> stackRowState[STACKS];
INT stackNoAttack[STACKS];

bool ValidType(INT type)
{
    return type >= 0 && type < static_cast<INT>(P_CreatureCount);
}

bool ValidStack(INT id)
{
    return id >= 0 && id < STACKS;
}

INT IdOf(const H3CombatCreature *stack)
{
    const INT id = stack ? stack->Index() : -1;
    return ValidStack(id) ? id : -1;
}

H3CombatCreature *StackById(INT id)
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!manager || !manager->dlg || !ValidStack(id))
        return nullptr;
    return &manager->stacks[id / 21][id % 21];
}

// The list is rebuilt at the next message of the battle window.
void Changed()
{
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        panel->RequestRefresh();
}

// x(first)..: id, icon, flags, ^name^, ^small text^, ^status bar hint^, ^right-click description^
bool ArgRow(INT first, RowDef &row)
{
    row.id = Era::x[first];
    if (row.id <= 0)
        return false;
    row.icon = Era::x[first + 1] > 0 ? Era::x[first + 1] : ICON_CUSTOM_DEFAULT;
    row.flags = Era::x[first + 2] & modeflag::ALL;
    row.name = source::ErmString(Era::x[first + 3]);
    row.sub = source::ErmString(Era::x[first + 4]);
    row.hint = source::ErmString(Era::x[first + 5]);
    row.rmc = source::ErmString(Era::x[first + 6]);
    return true;
}

void Put(std::vector<RowDef> &rows, const RowDef &row)
{
    for (RowDef &existing : rows)
        if (existing.id == row.id)
        {
            existing = row;
            return;
        }
    if (static_cast<INT>(rows.size()) < MAX_ROWS)
        rows.push_back(row);
}

void Erase(std::vector<RowDef> &rows, INT id)
{
    if (id == 0)
        rows.clear();
    else
        rows.erase(std::remove_if(rows.begin(), rows.end(), [id](const RowDef &r) { return r.id == id; }), rows.end());
}

bool Hidden(INT stackId, INT id)
{
    const std::vector<INT> &hidden = stackHidden[stackId];
    return std::find(hidden.begin(), hidden.end(), 0) != hidden.end() ||
           std::find(hidden.begin(), hidden.end(), id) != hidden.end();
}

void ResetBattleState()
{
    for (INT i = 0; i < STACKS; ++i)
    {
        stackRows[i].clear();
        stackHidden[i].clear();
        stackRowState[i].clear();
        stackNoAttack[i] = -1;
    }
}

// ------------------------------------------------------------------------------------------------ ERM functions
// !!FU(MVA_SetUnitNoAttack):P(unit)/(1 cannot attack, 0 can, -1 as the game);
void __stdcall SetUnitNoAttack(Era::TEvent *)
{
    const INT type = Era::x[1];
    if (!ValidType(type))
        return;
    const INT value = (std::max)(-1, (std::min)(1, Era::x[2]));
    if (value < 0)
        unitNoAttack.erase(type);
    else
        unitNoAttack[type] = value;
    Changed();
}

// !!FU(MVA_SetStackNoAttack):P(stack)/(1 cannot attack, 0 can, -1 as its unit);
void __stdcall SetStackNoAttack(Era::TEvent *)
{
    const INT id = Era::x[1];
    if (!ValidStack(id))
        return;
    stackNoAttack[id] = (std::max)(-1, (std::min)(1, Era::x[2]));
    Changed();
}

// !!FU(MVA_GetStackNoAttack):P(stack)/?(1 = cannot attack now)/?(own setting: -1 as its unit, 0, 1);
void __stdcall GetStackNoAttack(Era::TEvent *)
{
    const INT id = Era::x[1];
    H3CombatCreature *stack = StackById(id);
    Era::x[2] = stack && NoAttack(stack) ? 1 : 0;
    Era::x[3] = ValidStack(id) ? stackNoAttack[id] : -1;
}

// !!FU(MVA_AddUnitAction):P(unit)/(id)/(icon)/(flags)/^name^/^small text^/^hint^/^description^;
void __stdcall AddUnitAction(Era::TEvent *)
{
    const INT type = Era::x[1];
    RowDef row;
    if (!ValidType(type) || !ArgRow(2, row))
        return;
    Put(unitRows[type], row);
    Changed();
}

// !!FU(MVA_AddStackAction):P(stack)/(id)/(icon)/(flags)/^name^/^small text^/^hint^/^description^;
void __stdcall AddStackAction(Era::TEvent *)
{
    const INT id = Era::x[1];
    RowDef row;
    if (!ValidStack(id) || !ArgRow(2, row))
        return;
    Put(stackRows[id], row);
    std::vector<INT> &hidden = stackHidden[id];
    hidden.erase(std::remove(hidden.begin(), hidden.end(), row.id), hidden.end());
    Changed();
}

// !!FU(MVA_RemoveUnitAction):P(unit)/(id, 0 = all);
void __stdcall RemoveUnitAction(Era::TEvent *)
{
    const INT type = Era::x[1];
    const auto found = unitRows.find(type);
    if (found == unitRows.end())
        return;
    Erase(found->second, Era::x[2]);
    if (found->second.empty())
        unitRows.erase(found);
    Changed();
}

// !!FU(MVA_RemoveStackAction):P(stack)/(id, 0 = all);  also hides its unit's row of that id from this stack
void __stdcall RemoveStackAction(Era::TEvent *)
{
    const INT id = Era::x[1];
    if (!ValidStack(id))
        return;
    const INT row = Era::x[2];
    Erase(stackRows[id], row);
    if (row == 0)
        stackHidden[id].assign(1, 0);
    else if (!Hidden(id, row))
        stackHidden[id].push_back(row);
    Changed();
}

// !!FU(MVA_SetStackActionState):P(stack)/(id)/(1 usable, 0 greyed out)/^reason^;
void __stdcall SetStackActionState(Era::TEvent *)
{
    const INT id = Era::x[1];
    if (!ValidStack(id) || Era::x[2] <= 0)
        return;
    RowState &state = stackRowState[id][Era::x[2]];
    state.enabled = Era::x[3] != 0;
    state.reason = source::ErmString(Era::x[4]);
    Changed();
}

// !!FU(MVA_GetStackAction):P(stack)/?(action)/?(id of an ERM row);
// The mode of the stack whose turn it is (a human player's), until the next stack takes its turn: so it can be read
// in the triggers of its action too. Other stacks: 0.
void __stdcall GetStackAction(Era::TEvent *)
{
    eAction action = eAction::NONE;
    INT customId = 0;
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        panel->ModeOf(StackById(Era::x[1]), action, customId);
    Era::x[2] = static_cast<INT>(action);
    Era::x[3] = customId;
}

// !!FU(MVA_IsStackAction):P(stack)/(action)/(id, for action 10)/?(1 = that is its mode now);
void __stdcall IsStackAction(Era::TEvent *)
{
    eAction action = eAction::NONE;
    INT customId = 0;
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        panel->ModeOf(StackById(Era::x[1]), action, customId);
    const bool same = static_cast<INT>(action) == Era::x[2] && (action != eAction::CUSTOM || customId == Era::x[3]);
    Era::x[4] = same && action != eAction::NONE ? 1 : 0;
}

// !!FU(MVA_IsMagicArrow):P(stack)/?(1 = the magic arrow mode of Magical is on);
void __stdcall IsMagicArrow(Era::TEvent *)
{
    eAction action = eAction::NONE;
    INT customId = 0;
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        panel->ModeOf(StackById(Era::x[1]), action, customId);
    Era::x[2] = action == eAction::MAGIC_ARROW ? 1 : 0;
}

// !!FU(MVA_SelectStackAction):P(stack)/(action, 0 = its default action)/(id, for action 10)/?(1 = done);
// For the stack whose turn it is (a human player's), when that row is in its list and usable.
void __stdcall SelectStackAction(Era::TEvent *)
{
    BOOL done = FALSE;
    const INT action = Era::x[2];
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        if (action >= 0 && action < static_cast<INT>(eAction::COUNT))
            done = panel->SelectFromErm(StackById(Era::x[1]), static_cast<eAction>(action), Era::x[3]);
    Era::x[4] = done ? 1 : 0;
}

// !!FU(MVA_ResetStackAction):P(stack)/?(1 = done);  back to the default action
void __stdcall ResetStackAction(Era::TEvent *)
{
    BOOL done = FALSE;
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        done = panel->SelectFromErm(StackById(Era::x[1]), eAction::NONE, 0);
    Era::x[2] = done ? 1 : 0;
}

// !!FU(MVA_GetStackDefaultAction):P(stack)/?(action)/?(id of an ERM row);  the action its turn starts from now
void __stdcall GetStackDefaultAction(Era::TEvent *)
{
    eAction action = eAction::NONE;
    INT customId = 0;
    if (SwitcherDlgPanel *panel = ActionSwitcher::Get().Panel())
        panel->DefaultOf(StackById(Era::x[1]), action, customId);
    Era::x[2] = static_cast<INT>(action);
    Era::x[3] = customId;
}

// !!FU(MVA_GetMagical):P(stack)/?(1 under Magical)/?(turns left)/?(cost of one arrow)/?(1 = enough for an arrow);
void __stdcall GetMagical(Era::TEvent *)
{
    const magical::State m = magical::For(StackById(Era::x[1]));
    Era::x[2] = m.present ? 1 : 0;
    Era::x[3] = m.duration;
    Era::x[4] = m.cost;
    Era::x[5] = m.present && m.duration >= m.cost ? 1 : 0;
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetBattleState();
}

void __stdcall OnGameLeave(Era::TEvent *)
{
    ResetBattleState();
    unitRows.clear();
    unitNoAttack.clear();
}
} // namespace

std::vector<RowDef> RowsFor(const H3CombatCreature *stack)
{
    std::vector<RowDef> rows;
    const INT id = IdOf(stack);
    if (!stack)
        return rows;
    const auto unit = unitRows.find(stack->type);
    if (unit != unitRows.end())
        for (const RowDef &row : unit->second)
        {
            if (id >= 0 && Hidden(id, row.id))
                continue;
            // a stack row of the same id replaces its unit's
            bool replaced = false;
            if (id >= 0)
                for (const RowDef &own : stackRows[id])
                    replaced |= own.id == row.id;
            if (!replaced)
                rows.push_back(row);
        }
    if (id >= 0)
        for (const RowDef &own : stackRows[id])
            rows.push_back(own);
    return rows;
}

bool RowFor(const H3CombatCreature *stack, INT id, RowDef &row)
{
    for (const RowDef &r : RowsFor(stack))
        if (r.id == id)
        {
            row = r;
            return true;
        }
    return false;
}

bool RowEnabled(const H3CombatCreature *stack, INT id, std::string &reason)
{
    const INT stackId = IdOf(stack);
    reason.clear();
    if (stackId < 0)
        return true;
    const auto found = stackRowState[stackId].find(id);
    if (found == stackRowState[stackId].end() || found->second.enabled)
        return true;
    reason = found->second.reason;
    return false;
}

bool NoAttack(const H3CombatCreature *stack)
{
    if (!stack)
        return false;
    const INT id = IdOf(stack);
    if (id >= 0 && stackNoAttack[id] >= 0)
        return stackNoAttack[id] == 1;
    const auto found = unitNoAttack.find(stack->type);
    return found != unitNoAttack.end() && found->second == 1;
}

void Register()
{
    ResetBattleState();
    Era::RegisterHandler(SetUnitNoAttack, "MVA_SetUnitNoAttack");
    Era::RegisterHandler(SetStackNoAttack, "MVA_SetStackNoAttack");
    Era::RegisterHandler(GetStackNoAttack, "MVA_GetStackNoAttack");
    Era::RegisterHandler(AddUnitAction, "MVA_AddUnitAction");
    Era::RegisterHandler(AddStackAction, "MVA_AddStackAction");
    Era::RegisterHandler(RemoveUnitAction, "MVA_RemoveUnitAction");
    Era::RegisterHandler(RemoveStackAction, "MVA_RemoveStackAction");
    Era::RegisterHandler(SetStackActionState, "MVA_SetStackActionState");
    Era::RegisterHandler(GetStackAction, "MVA_GetStackAction");
    Era::RegisterHandler(IsStackAction, "MVA_IsStackAction");
    Era::RegisterHandler(IsMagicArrow, "MVA_IsMagicArrow");
    Era::RegisterHandler(SelectStackAction, "MVA_SelectStackAction");
    Era::RegisterHandler(ResetStackAction, "MVA_ResetStackAction");
    Era::RegisterHandler(GetStackDefaultAction, "MVA_GetStackDefaultAction");
    Era::RegisterHandler(GetMagical, "MVA_GetMagical");
    // Stack settings end with the battle (stack numbers are used again by the next one).
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
    Era::RegisterHandler(OnGameLeave, "OnGameLeave");
}
} // namespace custom

namespace magical
{
State For(const H3CombatCreature *stack)
{
    State s;
    if (!stack || JsonInt("magical.enabled", 1) == 0)
        return s;
    // The mod's Magical (its spell 32) marks the stack with spell 37; Lang json can name another one.
    const INT spell = JsonInt("magical.spell", 37);
    if (spell < 0 || spell >= 81)
        return s;
    s.duration = stack->activeSpellDuration[spell];
    s.present = s.duration > 0;
    const INT levelSpell = JsonInt("magical.level_spell", spell);
    s.level = levelSpell >= 0 && levelSpell < 81 ? stack->activeSpellLevel[levelSpell] : 0;
    // One magic arrow uses 3 turns, 2 at the Magical's third level (json magical.cost.<level>), as the mod's
    // Magical does.
    char key[48];
    snprintf(key, sizeof(key), "magical.cost.%d", s.level);
    s.cost = (std::max)(0, JsonInt(key, s.level >= 3 ? 2 : 3));
    return s;
}

INT Flags()
{
    return JsonInt("magical.flags", modeflag::ALL) & modeflag::ALL;
}
} // namespace magical
} // namespace switcher
