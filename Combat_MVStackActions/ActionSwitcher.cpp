#include "pch.h"
#include <map>
#include <algorithm>
#include <array>

#pragma comment(linker, "/EXPORT:SetOnBattleStackActionDetermination=_SetOnBattleStackActionDetermination@4")

namespace switcher
{
namespace
{
constexpr int kButtonX = 658;
constexpr int kButtonY = 4;
constexpr int kButtonWidth = 44;
constexpr int kButtonHeight = 36;
constexpr int kOptionSpacing = 47;
// Width of the moved stock buttons. The bar uses a 47 px pitch; 46 px lets replacement art up to
// that width (such as 46 px H2-style buttons) draw and click in full. The supplied 44 px art is unaffected.
constexpr int kStockButtonWidth = 46;
constexpr LPCSTR kButtonDef = "icmAltq.def";
constexpr INT kCursorArrowFrame = 6; // CRCOMBAT.def pointer
constexpr INT kCursorCombat = 2;
constexpr DWORD kAltRepeatMs = 500; // a hotkey "click" this soon after ALT was seen down or released is ALT's
INT actionDepth = 0;
// Width actually used for the action button: the stock DEF is 44 px, the H2-style one is 46 px.
int buttonWidth = kButtonWidth;
BOOL altHeld = FALSE;
DWORD altKeyTick = 0;  // when an ALT press was last used or released
DWORD altSeenTick = 0; // when ALT was last seen held down

struct Fallback
{
    LPCSTR hint, description;
};

const Fallback &FallbackText(eAction action)
{
    static const Fallback texts[] = {
        {"No action to choose.", "{Action button}\n\nThe button shows the stack's action. This stack has nothing to "
                                 "switch to."},
        {"Melee attack.", "{Melee attack}\n\nAttack in melee instead of shooting or casting a creature spell."},
        {"Shoot.", "{Shoot}\n\nAn ordinary shot at an enemy stack. Ammo and the usual shooting limits apply."},
        {"Creature spell: choose an enemy stack.",
         "{Creature spell}\n\nCast the creature's spell on an enemy. Spells on allies and raising the dead need no "
         "mode: in the ordinary modes the spell cursor shows over the ally or the corpse."},
        {"Move.", "{Move}\n\nOnly walk: no attack, no creature spell. A stack that raises the dead walks onto an "
                  "allied corpse without raising it (in the other modes it raises it)."},
        {"Attack and return.", "{Attack and return}\n\nReturn to the starting hex after attacking."},
        {"Attack and stay.", "{Attack and stay}\n\nStay next to the target after attacking."},
        {"Area shot: aim at a hex (G: on/off).",
         "{Area shot}\n\nThe hexes and stacks the shot hits light up under the mouse. Click a hex to shoot there; "
         "empty hexes and allies can be chosen too. The broken arrow shows half damage (range or walls). G or ESC "
         "goes back to the stack's base action. The centre hex and the six around it are hit. Uses one shot."},
        {"Breath in place: attack a stack up to two hexes away (G).",
         "{Breath in place}\n\nThe stack stays where it is and breathes on a stack up to two hexes away (also G; ESC "
         "or a right-click on the battlefield goes back to the base action). Next to the stack it is an ordinary "
         "attack. Two hexes away in a straight line with a stack in between, that stack is attacked and the breath "
         "goes on to the target; an ally in between does not strike back. Two hexes away with nothing in between, "
         "only the target is hit, and it cannot retaliate. Not available two hexes away in network battles."},
        {"Magic arrow (Magical): choose an enemy stack.",
         "{Magic arrow}\n\nMagical lets the stack shoot a magic arrow instead of its own attack. Each arrow uses "
         "some of Magical's turns: 2 at advanced level and above, 3 below. ESC goes back to the base action."},
        {"Special ability.", "{Special ability}"},
        {"Catapult: choose the wall to fire at.", "{Catapult}\n\nThe catapult fires at the castle walls."},
        {"First aid: choose an allied stack to heal.", "{First aid}\n\nThe first aid tent heals an allied stack."},
    };
    const INT index = static_cast<INT>(action);
    return texts[index >= 0 && index < static_cast<INT>(eAction::COUNT) ? index : 0];
}

// Status bar hint (rightClick false) or right-click description of a row; nullptr row: the stack has none.
LPCSTR ActionText(const ActionRow *row, bool rightClick, const H3CombatCreature *stack)
{
    if (row && row->action == eAction::CUSTOM)
    {
        static std::string text;
        if (rightClick)
            text = !row->rmc.empty() ? row->rmc : "{" + std::string(RowName(*row, stack)) + "}\n\n" + row->sub;
        else
            text = !row->hint.empty() ? row->hint : std::string(RowName(*row, stack));
        return text.c_str();
    }
    const eAction action = row ? row->action : eAction::NONE;
    const Fallback &fallback = FallbackText(action);
    char key[64];
    snprintf(key, sizeof(key), "%s.%s", rightClick ? "rmc" : "hint", ActionKey(action));
    return Text(key, rightClick ? fallback.description : fallback.hint);
}

bool IsWarMachine(const H3CombatCreature *stack)
{
    return stack->type >= eCreature::CATAPULT && stack->type <= eCreature::ARROW_TOWER;
}

bool OnField(INT hex)
{
    return hex >= 0 && hex < 187 && hex % 17 != 0 && hex % 17 != 16;
}

INT HexUnderMouse(H3CombatManager *manager)
{
    INT x = 0, y = 0;
    H3POINT::GetCursorPosition(x, y);
    return manager && manager->dlg ? manager->SquareAtCoordinates(x - manager->dlg->GetX(), y - manager->dlg->GetY())
                                   : -1;
}

H3CombatCreature *LiveStackAt(H3CombatManager *manager, INT hex)
{
    if (!manager || hex < 0 || hex >= 187)
        return nullptr;
    H3CombatCreature *stack = manager->squares[hex].GetCreature();
    return stack && stack->numberAlive > 0 ? stack : nullptr;
}

// The creature name the game shows for so many creatures (one: the singular).
LPCSTR CreatureName(const H3CombatCreature *stack, INT count)
{
    if (!stack)
        return "";
    LPCSTR name = count == 1 ? stack->info.nameSingular : stack->info.namePlural;
    if (!name || !name[0])
        name = stack->info.nameSingular;
    return name ? name : "";
}

// Creatures killed by so much damage (the top creature's lost hit points count).
INT KillsBy(const H3CombatCreature *target, INT damage)
{
    if (!target || damage <= 0)
        return 0;
    const INT hp = target->info.hitPoints > 0 ? target->info.hitPoints : 1;
    return (std::min)(target->numberAlive, (damage + target->healthLost) / hp);
}

// An .ert text by its number from the Lang json key (looked up once per number: .ert files or ERA), else the
// json's own text.
std::string ErtTemplate(LPCSTR ertKey, INT ertDefault, LPCSTR textKey, LPCSTR textDefault)
{
    static std::map<INT, std::string> found;
    const INT index = JsonInt(ertKey, ertDefault);
    if (index > 0)
    {
        auto it = found.find(index);
        if (it == found.end())
            it = found.emplace(index, source::ErmString(index)).first;
        if (!it->second.empty())
            return it->second;
    }
    return Text(textKey, textDefault);
}

// The magic arrow the Magical lets a stack shoot, as the mod's Magical counts it: the stack's creatures x their average
// damage ((least + most) / 2), from the Magical's second level on x their most damage; then the target's own
// protection from spells (Protection from Air / Fire..., the Golems' resistance) as the game applies it to Magic
// Arrow. An estimate for the status bar (flags with 16); !?FU(MVA_OnActionHint) may give the mod's own numbers
// (x6 damage, x7 kills).
INT MagicArrowDamage(H3CombatManager *manager, H3CombatCreature *stack, H3CombatCreature *target, INT level)
{
    if (!manager || !stack || !target)
        return 0;
    const INT64 count = (std::max)(stack->numberAlive, 0);
    const INT64 least = (std::max)(stack->info.damageLow, 0);
    const INT64 most = (std::max)(stack->info.damageHigh, 0);
    const INT64 base = level >= 2 ? count * most : count * (least + most) / 2;
    const INT damage = target->GetProtectiveSpellEffect(static_cast<INT>((std::min)(base, INT64(0x7FFFFFFF))),
                                                         eSpell::MAGIC_ARROW);
    return (std::max)(damage, 0);
}

// Older icmAltq.def files have fewer icons. Copies of existing frames stand in for any icon a supplied DEF does
// not have (the area shot looks like the shot, the new icons like the creature spell), so an older DEF still works.
void AddMissingFrames(H3LoadedDef *def)
{
    if (!def || !def->groupsCount || !def->groups[0] || def->groups[0]->count < 21)
        return;
    const INT needed = static_cast<INT>(eAction::COUNT) * 3;
    auto group = def->groups[0];
    if (static_cast<INT>(group->count) >= needed)
        return;
    // AddFrameToGroup only fills preallocated slots; it does not grow the array.
    auto frames = static_cast<H3DefFrame **>(H3Realloc(group->frames, needed * sizeof(H3DefFrame *)));
    if (!frames)
        return;
    group->frames = frames;
    group->spritesSize = needed;
    while (static_cast<INT>(def->groups[0]->count) < needed)
    {
        const INT frame = def->groups[0]->count;
        const eAction action = static_cast<eAction>(frame / 3);
        const eAction donor = action == eAction::AREA_SHOT ? eAction::SHOOT
                              : action >= eAction::MAGIC_ARROW ? eAction::CAST
                                                               : eAction::MELEE;
        H3DefFrame *source = def->GetGroupFrame(0, static_cast<INT>(donor) * 3 + frame % 3);
        H3DefFrame *copy = H3ObjectAllocator<H3DefFrame>().allocate(1);
        if (!copy)
            return;
        libc::memcpy(copy, source, sizeof(*copy));
        copy->rawData = ByteAllocator().allocate(source->rawDataSize);
        if (!copy->rawData)
        {
            H3Free(copy);
            return;
        }
        libc::memcpy(copy->rawData, source->rawData, source->rawDataSize);
        def->AddFrameToGroup(0, copy);
    }
}

// The button's picture: the icon's normal / pressed frames, or its greyed frame for both when the button only
// shows a fixed action (it still takes clicks, to say why nothing changes).
void SetButtonIcon(H3DlgCustomButton *button, INT icon, bool greyed)
{
    H3LoadedDef *def = button->GetDef();
    const INT normal = IconFrame(def, icon, greyed ? 2 : 0);
    if (normal < 0)
        return;
    const INT disabled = IconFrame(def, icon, 2);
    button->SetFrame(normal);
    button->SetClickFrame(greyed ? normal : IconFrame(def, icon, 1));
    // Native drawing also uses disabled and selected frames. Its defaults are 2 and 3; frame 3 would show melee.
    IntAt(reinterpret_cast<INT>(button) + 0x3C) = disabled;
    IntAt(reinterpret_cast<INT>(button) + 0x40) = normal;
}

void RefreshInput()
{
    // This H3API header points P_InputManager at the pathfinder (0x6992D4).
    // The native input queue used by the original selector is at 0x699530.
    THISCALL_1(INT, 0x4ECCD0, *reinterpret_cast<H3InputManager **>(0x699530));
}

bool AltDown()
{
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
}

bool IsDigitKey(INT key, INT &index)
{
    // Scancodes: 1..9 are 2..10; the keypad's 1..9 are 79 80 81 75 76 77 71 72 73.
    if (key >= 2 && key <= 10)
    {
        index = key - 2;
        return true;
    }
    static const INT keypad[9] = {79, 80, 81, 75, 76, 77, 71, 72, 73};
    for (INT i = 0; i < 9; ++i)
        if (key == keypad[i])
        {
            index = i;
            return true;
        }
    return false;
}

bool IsSpecialMode(eAction action)
{
    return action == eAction::AREA_SHOT || action == eAction::BREATH || action == eAction::MAGIC_ARROW ||
           action == eAction::CUSTOM;
}
} // namespace

ActionSwitcher *ActionSwitcher::instance = nullptr;
SwitcherDlgPanel *SwitcherDlgPanel::instance = nullptr;

DllExport bool SetState(const bool enabled)
{
    return ActionSwitcher::Get().SetPluginState(enabled);
}

DllExport BOOL __stdcall SetOnBattleStackActionDetermination(const INT functionId)
{
    return ActionSwitcher::Get().SetActionDeterminationCallback(functionId);
}

SwitcherDlgPanel::SwitcherDlgPanel(H3CombatBottomPanel *panel)
    : bottomPanel(panel), dialog(static_cast<H3CombatDlg *>(panel->GetParent()))
{
    // AddItem registers the controls with the dialog and applies the panel offset.
    // The native panel constructor must have finished before calling it.
    actionSwitchButton = H3DlgCustomButton::Create(kButtonX, kButtonY, kButtonWidth, kButtonHeight, BUTTON_ID,
                                                   kButtonDef, SwitchPanelButtonProcedure, 0, 1);
    if (!actionSwitchButton)
        return;
    // ALT changes the mode without opening the list. It is read in the combat procedure; the hotkey is kept too,
    // for setups where the key itself does not reach the procedure. Its "click" is told apart from a mouse click
    // (ALT seen held, or the mouse not on the button) and never opens the list.
    actionSwitchButton->AddHotkey(static_cast<INT>(eVKey::H3VK_ALT));
    AddMissingFrames(actionSwitchButton->GetDef());
    // Draw and click the whole frame when the DEF is wider than the stock 44 px.
    buttonWidth = kButtonWidth;
    if (H3LoadedDef *def = actionSwitchButton->GetDef())
        buttonWidth = (std::max)(kButtonWidth, (std::min)(static_cast<int>(def->widthDEF), kOptionSpacing - 1));
    actionSwitchButton->SetWidth(static_cast<UINT16>(buttonWidth));
    panel->AddItem(actionSwitchButton);

    menu.item = H3DlgPcx16::Create(0, -ActionMenu::HeightFor(1), ActionMenu::WIDTH, ActionMenu::HeightFor(1), MENU_ID,
                                   nullptr);
    if (menu.item)
    {
        panel->AddItem(menu.item);
        menu.item->HideDeactivate();
    }
    instance = this;
    UpdateButtonStates();
}

SwitcherDlgPanel::~SwitcherDlgPanel()
{
    aoe::ResetTargeting(P_CombatManager->Get());
    breath::Reset();
    // The combat panel owns and destroys all registered dialog items (ActionMenu frees its own picture).
    if (instance == this)
        instance = nullptr;
}

BOOL SwitcherDlgPanel::IsEligibleForCurrentPlayer(H3CombatManager *manager) const
{
    if (!manager || manager->dlg != dialog || !manager->activeStack || manager->tacticsPhase ||
        manager->autoCombat || P_AutoSolo || manager->IsHiddenBattle())
        return FALSE;
    const int side = manager->currentActiveSide;
    if (side < 0 || side > 1 || !manager->isNotAI[side])
        return FALSE;
    if (THISCALL_2(BOOL8, 0x474520, manager, manager->activeStack))
        return FALSE;
    return manager->heroOwner[side] == P_Game->Get()->GetPlayerID();
}

BOOL SwitcherDlgPanel::CanInteract(H3CombatManager *manager) const
{
    return !actionDepth && manager && manager->action == eCombatAction::CANCEL && IsEligibleForCurrentPlayer(manager);
}

BOOL SwitcherDlgPanel::IsActiveFor(const H3CombatCreature *stack) const
{
    H3CombatManager *manager = P_CombatManager->Get();
    return stack && currentStack == stack && manager && manager->activeStack == stack && !checkingAvailability &&
           !checkingMovement && IsEligibleForCurrentPlayer(manager);
}

INT SwitcherDlgPanel::ModeFlags() const
{
    switch (selectedAction)
    {
    case eAction::AREA_SHOT:
    case eAction::BREATH:
        return modeflag::STAND_STILL;
    case eAction::MAGIC_ARROW:
        return magicFlags;
    case eAction::CUSTOM: {
        const ActionRow *row = SelectedRow();
        return row ? row->flags : 0;
    }
    default:
        return 0;
    }
}

BOOL SwitcherDlgPanel::IsStandStillFor(const H3CombatCreature *stack) const
{
    if (!stack || stack != currentStack || checkingAvailability || checkingMovement)
        return FALSE;
    if (passTurnPending)
        return TRUE;
    H3CombatManager *manager = P_CombatManager->Get();
    return manager && manager->activeStack == stack && IsEligibleForCurrentPlayer(manager) &&
           (ModeFlags() & modeflag::STAND_STILL);
}

BOOL SwitcherDlgPanel::IsBreathModeFor(const H3CombatCreature *stack) const
{
    return GetSelectedAction() == eAction::BREATH && IsActiveFor(stack);
}

void SwitcherDlgPanel::ModeOf(const H3CombatCreature *stack, eAction &action, INT &customId) const
{
    action = eAction::NONE;
    customId = 0;
    if (!stack || stack != currentStack)
        return;
    action = selectedAction;
    customId = GetSelectedCustom();
}

const ActionRow *SwitcherDlgPanel::FindRow(eAction action, INT customId) const
{
    for (const ActionRow &row : rows)
        if (row.Is(action, customId))
            return &row;
    return nullptr;
}

const ActionRow *SwitcherDlgPanel::BaseRow() const
{
    if (rows.empty())
        return nullptr;
    const ActionRow *row = nullptr;
    // Magical's magic arrow while there is enough Magical for one; then the creature spell of a caster with casts
    // left (Faerie Dragon...). Otherwise a unit that cannot attack starts from moving; a shooter that can shoot
    // from shooting; a strike-and-return unit from returning; anything else from melee.
    if ((row = FindRow(eAction::MAGIC_ARROW)) != nullptr && row->enabled)
        return row;
    if (castDefault && (row = FindRow(eAction::CAST)) != nullptr && row->enabled)
        return row;
    if (noAttack && (row = FindRow(eAction::MOVE)) != nullptr)
        return row;
    for (eAction action : {eAction::SHOOT, eAction::RETURN, eAction::MELEE, eAction::NO_RETURN, eAction::MOVE,
                           eAction::CAST})
        if ((row = FindRow(action)) != nullptr && row->enabled)
            return row;
    // Nothing plain is usable now: the first row, greyed (its restrictions still hold).
    return &rows.front();
}

const ActionRow *SwitcherDlgPanel::NextAvailableRow() const
{
    if (rows.size() < 2)
        return nullptr;
    size_t start = 0;
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].Is(selectedAction, selectedCustom))
            start = i;
    for (size_t step = 1; step < rows.size(); ++step)
    {
        const ActionRow &row = rows[(start + step) % rows.size()];
        if (row.enabled)
            return &row;
    }
    return nullptr;
}

void SwitcherDlgPanel::InitNewStackAttackType()
{
    // Availability queries must see the settled battlefield, outside animations.
    if (actionDepth || checkingAvailability)
    {
        actionsNeedRefresh = TRUE;
        return;
    }
    H3CombatManager *manager = P_CombatManager->Get();
    const auto oldRows = rows.size();
    const eAction oldSelection = selectedAction;
    const INT oldCustom = selectedCustom;
    // Whether the player is on the stack's default action: when the default changes during the turn (Magical cast
    // on the stack...), the button follows it.
    const ActionRow *oldBaseRow = BaseRow();
    const eAction oldBase = oldBaseRow ? oldBaseRow->action : eAction::NONE;
    const INT oldBaseCustom = oldBaseRow ? oldBaseRow->customId : 0;
    const bool wasOnBase = oldBaseRow && oldBaseRow->Is(oldSelection, oldCustom);
    actionsNeedRefresh = FALSE;
    rows.clear();
    actionOptions = StackActionOptions{};
    scriptBlocked = StackActionOptions{};
    noAttack = FALSE;
    castDefault = FALSE;
    raises = FALSE;
    if (!IsEligibleForCurrentPlayer(manager))
    {
        if (oldSelection == eAction::AREA_SHOT)
            aoe::ResetTargeting(manager);
        currentStack = nullptr;
        selectedAction = eAction::NONE;
        selectedCustom = 0;
        buttonNeedsRedraw |= oldSelection != eAction::NONE || oldRows != 0;
        battlefieldNeedsRedraw |= menuOpen;
        menuOpen = FALSE;
        UpdateButtonStates();
        return;
    }

    H3CombatCreature *stack = manager->activeStack;
    // A new turn of a stack always starts from its base action.
    const bool newTurn = currentStack != stack || currentTurn != manager->turn;
    currentStack = stack;
    currentTurn = manager->turn;
    const INT stackId = stack->Index();

    bool canAct = false, hasShooting = false, hasArea = false, hasSpell = false, hasReturn = false, hasBreath = false;
    checkingAvailability = TRUE;
    if (stack->numberAlive > 0 && !stack->activeSpellDuration[eSpell::BLIND] &&
        !stack->activeSpellDuration[eSpell::STONE] && !stack->activeSpellDuration[eSpell::PARALYZE])
    {
        // What the unit can do at all (rows), then what it can do now (enabled rows).
        canAct = true;
        const bool warMachine = IsWarMachine(stack);
        noAttack = custom::NoAttack(stack);
        hasShooting = !noAttack && stack->info.shooter && stack->type != eCreature::CATAPULT;
        hasArea = !noAttack && aoe::HasAbility(stack);
        const INT castSource = warMachine ? source::CAST_NONE : source::CastSource(stack);
        raises = !warMachine && source::CanResurrect(stack);
        hasReturn = !noAttack && !warMachine && source::HasStrikeAndReturn(stack);
        hasBreath = !noAttack && breath::HasAbility(stack);

        actionOptions.melee = !warMachine && !noAttack;
        actionOptions.shoot = hasShooting && ActionSwitcher::CanShootNormally(stack);
        actionOptions.areaShot = hasArea && aoe::IsAvailable(stack);
        actionOptions.attackReturn = hasReturn;
        actionOptions.breath = hasBreath;
        if (castSource != source::CAST_NONE && stack->info.spellCharges > 0)
        {
            for (int hex = 0; hex < 187; ++hex)
            {
                H3CombatCreature *target = manager->squares[hex].GetCreature();
                if (!target || target->numberAlive <= 0)
                {
                    // Only reachable empty/corpse spell targets compete with walking.
                    if (!actionOptions.castHex &&
                        (THISCALL_2(BOOL8, 0x4470F0, stack, hex) || THISCALL_2(BOOL8, 0x4473E0, stack, hex)) &&
                        CanMoveToHex(manager, stack, hex))
                        actionOptions.castHex = TRUE;
                    continue;
                }
                BOOL &canCast =
                    target->GetSide() == stack->GetSide() ? actionOptions.castAlly : actionOptions.castEnemy;
                if (!canCast && THISCALL_2(BOOL8, 0x4473E0, stack, hex))
                    canCast = TRUE;
            }
        }
        // Only a spell on enemies gets the "creature spell" row. Spells on allies and raising the dead are cast in
        // the ordinary modes: the spell cursor over the ally / the corpse, as in the game. A spell the game knows
        // only by trying (the Typhon editor's, Combat_MvStackAbility's): once it could hit an enemy, the row stays
        // for the battle, greyed when there is no target or no cast left.
        const bool validStack = stackId >= 0 && stackId < 42;
        if (castSource == source::CAST_ASK && actionOptions.castEnemy && validStack)
            castEnemySeen[stackId] = true;
        hasSpell = castSource == source::CAST_ENEMY ||
                   (castSource == source::CAST_ASK && validStack && castEnemySeen[stackId]);
        // A caster starts its turns casting while it can (json cast_default: "0" no, "1" yes).
        char key[48];
        snprintf(key, sizeof(key), "cast_default.%d", stack->type);
        castDefault = hasSpell && JsonInt(key, 1) != 0;
    }
    const StackActionOptions physical = actionOptions;
    ActionSwitcher::Get().DetermineStackActions(stack, actionOptions);
    checkingAvailability = FALSE;
    // What the ERM determination took away from what the game allows: only that is enforced by the hooks, so a
    // shot an ERM script makes possible later in the turn is not refused.
    scriptBlocked.melee = physical.melee && !actionOptions.melee;
    scriptBlocked.shoot = physical.shoot && !actionOptions.shoot;
    scriptBlocked.areaShot = physical.areaShot && !actionOptions.areaShot;
    scriptBlocked.castEnemy = physical.castEnemy && !actionOptions.castEnemy;
    scriptBlocked.castAlly = physical.castAlly && !actionOptions.castAlly;
    scriptBlocked.castHex = physical.castHex && !actionOptions.castHex;
    scriptBlocked.attackReturn = physical.attackReturn && !actionOptions.attackReturn;
    scriptBlocked.breath = physical.breath && !actionOptions.breath;

    LPCSTR disabledByScript = Text("reason.disabled", "Not allowed now");
    auto reasonFor = [&](BOOL allowed, BOOL physicallyAllowed, LPCSTR why) -> std::string {
        return allowed ? std::string() : physicallyAllowed ? disabledByScript : (why ? why : "");
    };
    auto add = [&](eAction action, BOOL enabled, const std::string &reason) -> ActionRow & {
        ActionRow row;
        row.action = action;
        row.enabled = enabled;
        if (!enabled)
            row.reason = reason;
        rows.push_back(row);
        return rows.back();
    };
    if (canAct && (stack->type == eCreature::CATAPULT || stack->type == eCreature::FIRST_AID_TENT))
    {
        // The catapult and the first aid tent have one thing to do: their own button, fixed.
        add(stack->type == eCreature::CATAPULT ? eAction::CATAPULT : eAction::FIRST_AID, TRUE, std::string());
    }
    else if (canAct)
    {
        // The base attack row first: melee (or return / stay); a unit that cannot attack has "move" instead.
        if (noAttack)
            add(eAction::MOVE, TRUE, std::string());
        else if (actionOptions.melee || physical.melee)
        {
            if (hasReturn)
            {
                const BOOL allowed = actionOptions.melee && actionOptions.attackReturn;
                const std::string why = reasonFor(allowed, physical.melee, disabledByScript);
                add(eAction::RETURN, allowed, why);
                add(eAction::NO_RETURN, allowed, why);
            }
            else
                add(eAction::MELEE, actionOptions.melee, reasonFor(actionOptions.melee, physical.melee, disabledByScript));
        }
        if (hasShooting)
        {
            LPCSTR why = stack->info.numberShots <= 0 ? Text("reason.no_shots", "No shots left")
                                                      : Text("reason.cannot_shoot", "Enemies too close");
            add(eAction::SHOOT, actionOptions.shoot, reasonFor(actionOptions.shoot, physical.shoot, why));
        }
        if (hasArea)
        {
            LPCSTR why = stack->info.numberShots <= 0 ? Text("reason.no_shots", "No shots left")
                                                      : Text("reason.cannot_shoot", "Enemies too close");
            add(eAction::AREA_SHOT, actionOptions.areaShot, reasonFor(actionOptions.areaShot, physical.areaShot, why));
        }
        if (hasSpell)
        {
            const BOOL allowed = actionOptions.castEnemy;
            const BOOL physicallyAllowed = physical.castEnemy;
            LPCSTR why = stack->info.spellCharges <= 0 ? Text("reason.no_charges", "No casts left")
                                                       : Text("reason.no_target", "No target");
            add(eAction::CAST, allowed, reasonFor(allowed, physicallyAllowed, why));
        }
        const magical::State magic = magical::For(stack);
        magicFlags = magical::Flags();
        if (magic.present)
        {
            ErtValues v;
            v.Set("Y1", magic.cost);
            v.Set("Y2", magic.duration);
            add(eAction::MAGIC_ARROW, magic.duration >= magic.cost,
                FormatErt(Text("magical.reason", "Magical too short (needs %Y1, has %Y2)"), v));
        }
        if (raises && !noAttack)
            add(eAction::MOVE, actionOptions.castHex,
                reasonFor(actionOptions.castHex, physical.castHex,
                          stack->info.spellCharges <= 0 ? Text("reason.no_charges", "No casts left")
                                                        : Text("reason.no_corpse", "No corpse within reach")));
        if (hasBreath)
            add(eAction::BREATH, actionOptions.breath && actionOptions.melee,
                reasonFor(actionOptions.breath && actionOptions.melee, physical.breath, disabledByScript));
        // Rows of the mod's ERM abilities (MVA_AddUnitAction / MVA_AddStackAction), in the order they were added.
        for (const custom::RowDef &def : custom::RowsFor(stack))
        {
            std::string reason;
            const bool enabled = custom::RowEnabled(stack, def.id, reason);
            ActionRow &row = add(eAction::CUSTOM, enabled, reason.empty() ? std::string(disabledByScript) : reason);
            row.customId = def.id;
            row.icon = def.icon;
            row.flags = def.flags;
            row.name = def.name;
            row.sub = def.sub;
            row.hint = def.hint;
            row.rmc = def.rmc;
        }
    }

    if (newTurn)
    {
        if (menuOpen)
            battlefieldNeedsRedraw = TRUE;
        menuOpen = FALSE;
        hoveredRow = -1;
        breathHintHex = modeHintHex = -1;
        blockedAttackHex = noAttackHintHex = -1;
        reportedAction = eAction::NONE;
        reportedCustom = 0;
        lastStandStill = FALSE;
    }
    const ActionRow *row = newTurn ? nullptr : SelectedRow();
    // Still on the old default and the default changed (Magical cast on the stack during its turn: the magic arrow;
    // Magical gone: back to the attack): take the new one.
    const ActionRow *newBase = BaseRow();
    if (row && wasOnBase && newBase && !newBase->Is(oldBase, oldBaseCustom))
        row = nullptr;
    if (!row || !row->enabled)
    {
        const ActionRow *base = BaseRow();
        selectedAction = base ? base->action : eAction::NONE;
        selectedCustom = base ? base->customId : 0;
    }
    if (oldSelection == eAction::AREA_SHOT && selectedAction != eAction::AREA_SHOT)
        aoe::ResetTargeting(manager);
    if (!Switchable())
    {
        battlefieldNeedsRedraw |= menuOpen;
        menuOpen = FALSE;
    }
    menuNeedsRender = TRUE;
    const bool changed = oldSelection != selectedAction || oldCustom != selectedCustom;
    buttonNeedsRedraw |= oldRows != rows.size() || changed || newTurn;
    if (newTurn || changed)
    {
        // Called at the next message of the battle window, when everything is settled.
        actionChangedPending = TRUE;
        changeCause = newTurn ? changecause::TURN_START : changecause::AUTO;
    }
    // A default that stands still (magic arrow...) needs the movement range redone, as SelectAction does.
    const BOOL standStill = (ModeFlags() & modeflag::STAND_STILL) != 0;
    if (standStill != lastStandStill)
        shadingNeedsRegen = TRUE;
    if ((newTurn || changed || oldRows != rows.size()) && source::DebugEnabled())
    {
        char list[160] = "";
        for (const ActionRow &r : rows)
        {
            const size_t used = strlen(list);
            snprintf(list + used, sizeof(list) - used, "%s%d%s", used ? "," : "", static_cast<INT>(r.action),
                     r.enabled ? "" : "(off)");
        }
        source::DebugLog("turn: stack %d type %d, MSA kind %d, raises %d, no attack %d, charges %d, rows [%s], "
                         "action %d%s, explosion hook %s",
                         stackId, stack->type, source::StackKind(stack), raises, noAttack, stack->info.spellCharges,
                         list, static_cast<INT>(selectedAction), newTurn ? " (new turn)" : "",
                         aoe::SplashHooked() ? "on" : "OFF");
    }
    PublishStrikeReturn();
    UpdateButtonStates();
}

BOOL SwitcherDlgPanel::CanMoveToHex(H3CombatManager *manager, H3CombatCreature *stack, const INT hex)
{
    if (hex < 0 || hex >= 187 || hex % 17 == 0 || hex % 17 == 16 || stack->info.cannotMove ||
        stack->GetStackSpeed() <= 0 || !stack->dendroidBinder.IsEmpty())
        return FALSE;

    // Ask the native cursor/pathfinder with creature casting suppressed. This
    // respects obstacles, double width, flight and movement range. Cursor queries
    // write target fields, so they must not replace the player's actual target.
    const INT targetSide = stack->_f_10;
    const INT targetIndex = stack->_f_14;
    const INT destination = stack->battlefieldDestination;
    checkingMovement = TRUE;
    const INT cursor = THISCALL_2(INT, 0x475DC0, manager, hex);
    checkingMovement = FALSE;
    stack->_f_10 = targetSide;
    stack->_f_14 = targetIndex;
    stack->battlefieldDestination = destination;
    return cursor == 1 || cursor == 2;
}

void SwitcherDlgPanel::UpdateMenuLayout()
{
    if (!menu.item || !actionSwitchButton)
        return;
    if (menuNeedsRender)
    {
        menuNeedsRender = FALSE;
        LPCSTR title = currentStack && currentStack->info.nameSingular ? currentStack->info.nameSingular : "";
        menu.Render(rows, SelectedRow(), title, actionSwitchButton->GetDef(), hoveredRow, currentStack,
                    option::ButtonShowsNext(), hoveredOption);
    }
    // Above the bottom bar, right edge on the button's right edge.
    const INT left = actionSwitchButton->GetX() + buttonWidth - ActionMenu::WIDTH;
    const INT top = actionSwitchButton->GetY() - kButtonY - menu.height - 2;
    menu.item->SetX(static_cast<UINT16>(left));
    menu.item->SetY(static_cast<UINT16>(top));
}

void SwitcherDlgPanel::UpdateButtonStates()
{
    H3CombatManager *manager = P_CombatManager->Get();
    const BOOL eligible = IsEligibleForCurrentPlayer(manager) && currentStack == manager->activeStack;
    const BOOL switchable = eligible && Switchable();
    if (menu.item)
    {
        if (switchable && menuOpen)
        {
            UpdateMenuLayout();
            menu.item->Show();
        }
        else
            menu.item->HideDeactivate();
    }
    if (!actionSwitchButton)
        return;
    // The button shows the current action, or (the player's choice in the list, kept for every battle) the action
    // ALT switches to, as WoG's button did. A stack with one action has that action fixed and greyed.
    const ActionRow *current = eligible ? SelectedRow() : nullptr;
    const ActionRow *next = switchable && option::ButtonShowsNext() ? NextAvailableRow() : nullptr;
    const ActionRow *row = next ? next : current;
    // The texts stay where the button can read them while it lives (rows are rebuilt).
    static char hint[256];
    static char description[1024];
    if (!eligible)
        snprintf(hint, sizeof(hint), "%s", Text("button.hint_idle", "Action button: the action of your stack."));
    else if (next)
        snprintf(hint, sizeof(hint),
                 Text("button.hint_next", "Next action: %s. Click: list of actions, ALT: switch to it."),
                 RowName(*next, currentStack));
    else
        snprintf(hint, sizeof(hint),
                 switchable ? Text("button.hint", "Current action: %s. Click: list of actions, ALT: next action.")
                            : Text("button.hint_fixed", "Current action: %s (nothing to switch to)."),
                 row ? RowName(*row, currentStack) : Text("row.none.name", "No action"));
    snprintf(description, sizeof(description), "%s", ActionText(row, true, currentStack));
    actionSwitchButton->SetHints(hint, description, FALSE);
    SetButtonIcon(actionSwitchButton, row ? row->Icon() : static_cast<INT>(eAction::NONE), !switchable);
    if (!eligible)
    {
        actionSwitchButton->Show();
        actionSwitchButton->DeActivate();
        actionSwitchButton->RemoveState(eControlState::PRESSED | eControlState::SELECTED);
        actionSwitchButton->Shade();
    }
    else
    {
        actionSwitchButton->UnShade();
        actionSwitchButton->ShowActivate();
    }
}

void SwitcherDlgPanel::PublishStrikeReturn() const
{
    // The mod's ERM damage hint reads i^StrikeReturn^: 20 = return after the attack, 17 = stay.
    if (currentStack && (FindRow(eAction::RETURN) || FindRow(eAction::NO_RETURN)))
        source::SetErmInt("StrikeReturn", selectedAction == eAction::NO_RETURN ? 17 : 20);
}

// !?FU(MVA_OnActionChanged): x1 stack, x2 action, x3 id of an ERM row, x4 why (changecause), x5/x6 the action and
// id before. A change the script makes inside it (MVA_SelectStackAction...) is told after it returns.
void SwitcherDlgPanel::FireActionChanged(INT cause)
{
    actionChangedPending = TRUE;
    changeCause = cause;
    FlushActionChanged();
}

void SwitcherDlgPanel::FlushActionChanged()
{
    static bool firing = false;
    if (firing)
        return; // the call running now picks it up when the script returns
    firing = true;
    for (INT guard = 0; actionChangedPending && guard < 8; ++guard)
    {
        actionChangedPending = FALSE;
        if (!currentStack)
            break;
        const INT cause = changeCause;
        const eAction before = reportedAction;
        const INT beforeCustom = reportedCustom;
        reportedAction = selectedAction;
        reportedCustom = GetSelectedCustom();
        // A script's own change that ends where it started is not news; the player's re-pick of a row is.
        if (cause == changecause::ERM && before == reportedAction && beforeCustom == reportedCustom)
            continue;
        const INT function = source::ErmFunctionId("MVA_OnActionChanged");
        if (function <= 0)
            continue;
        const INT args[6] = {currentStack->Index(), static_cast<INT>(reportedAction), reportedCustom, cause,
                             static_cast<INT>(before), beforeCustom};
        source::CallErm(function, args, 6, nullptr);
        if (instance != this)
            break;
    }
    actionChangedPending = FALSE;
    firing = false;
}

void SwitcherDlgPanel::RegenerateShading(H3CombatManager *manager)
{
    // Movement shading for the current mode (stand-still modes have none), redrawn from the clean background.
    shadingNeedsRegen = FALSE;
    lastStandStill = (ModeFlags() & modeflag::STAND_STILL) != 0;
    THISCALL_3(INT, 0x4934B0, manager, 0, 1);
    manager->doNotDrawShade = FALSE;
    battlefieldNeedsRedraw = TRUE;
}

void SwitcherDlgPanel::OpenMenu(const BOOL open)
{
    const BOOL value = open && Switchable();
    if (menuOpen == value)
        return;
    menuOpen = value;
    hoveredRow = -1;
    hoveredOption = -1;
    menuNeedsRender = TRUE;
    battlefieldNeedsRedraw = TRUE;
    if (value && selectedAction == eAction::AREA_SHOT)
        aoe::Leave(P_CombatManager->Get());
    UpdateButtonStates();
    if (value)
        ShowStatus(Text("menu.status", "Choose the stack's action."));
}

void SwitcherDlgPanel::ShowStatus(LPCSTR text)
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!manager || !manager->dlg || !text)
        return;
    static char shown[512];
    if (text != shown)
    {
        strncpy(shown, text, sizeof(shown) - 1);
        shown[sizeof(shown) - 1] = '\0';
    }
    THISCALL_4(void, 0x4729D0, manager->dlg, shown, 0, 1);
}

void SwitcherDlgPanel::ShowRowHint(const INT row)
{
    if (row < 0 || row >= static_cast<INT>(rows.size()))
        return;
    const ActionRow &r = rows[row];
    if (r.enabled)
    {
        ShowStatus(ActionText(&r, false, currentStack));
        return;
    }
    static char text[256];
    snprintf(text, sizeof(text), "%s: %s", RowName(r, currentStack), r.reason.c_str());
    ShowStatus(text);
}

void SwitcherDlgPanel::ShowFixedMessage()
{
    std::string text = Text("button.fixed", "This stack has no other action to switch to.");
    if (rows.size() == 1 && !rows[0].enabled && !rows[0].reason.empty())
        text += std::string(" (") + RowName(rows[0], currentStack) + ": " + rows[0].reason + ")";
    ShowStatus(text.c_str());
}

void SwitcherDlgPanel::SelectAction(eAction action, INT customId, H3CombatManager *manager, INT cause)
{
    const ActionRow *row = FindRow(action, customId);
    if (!CanInteract(manager) || !row || !row->enabled)
        return;
    if (menuOpen)
    {
        menuOpen = FALSE;
        battlefieldNeedsRedraw = TRUE;
    }
    const bool changed = !row->Is(selectedAction, selectedCustom);
    if (changed && selectedAction == eAction::AREA_SHOT)
        aoe::ResetTargeting(manager);
    selectedAction = action;
    selectedCustom = action == eAction::CUSTOM ? customId : 0;
    breathHintHex = modeHintHex = -1;
    PublishStrikeReturn();
    // Recalculate the native cursor at the next mouse message, even on the same hex.
    manager->mouseCoord = -1;
    manager->moveType = -99;
    buttonNeedsRedraw = TRUE;
    menuNeedsRender = TRUE;
    UpdateButtonStates();
    // Regenerate the movement shading (stand-still modes have none), redraw from the clean background, and
    // enqueue a mouse move to update the cursor and the hint even on the same hex.
    RegenerateShading(manager);
    Refresh();
    RefreshInput();
    // What the new mode does, on the status bar (ERM rows: their hint).
    if (const ActionRow *selected = SelectedRow())
        ShowStatus(ActionText(selected, false, currentStack));
    // Every change, and the player's pick of the row that is already chosen (a script may open its window again).
    if (changed || cause == changecause::PLAYER)
        FireActionChanged(cause);
}

void SwitcherDlgPanel::SelectBase(H3CombatManager *manager, INT cause)
{
    if (const ActionRow *base = BaseRow())
        SelectAction(base->action, base->customId, manager, cause);
}

BOOL SwitcherDlgPanel::SelectFromErm(const H3CombatCreature *stack, eAction action, INT customId)
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!stack || !manager || manager->activeStack != stack || !CanInteract(manager))
        return FALSE;
    if (actionsNeedRefresh || currentStack != stack || currentTurn != manager->turn)
        InitNewStackAttackType();
    if (currentStack != stack)
        return FALSE;
    if (action == eAction::NONE)
    {
        // The stack's default action (what its turn started from).
        const ActionRow *base = BaseRow();
        if (!base)
            return FALSE;
        action = base->action;
        customId = base->customId;
    }
    const ActionRow *row = FindRow(action, customId);
    if (!row || !row->enabled)
        return FALSE;
    SelectAction(action, customId, manager, changecause::ERM);
    return TRUE;
}

void SwitcherDlgPanel::DefaultOf(const H3CombatCreature *stack, eAction &action, INT &customId) const
{
    action = eAction::NONE;
    customId = 0;
    if (!stack || stack != currentStack)
        return;
    if (const ActionRow *base = BaseRow())
    {
        action = base->action;
        customId = base->customId;
    }
}

void SwitcherDlgPanel::CycleByAlt(H3CombatManager *manager)
{
    // Once per key press; the list stays as it is (closed, or open and redrawn).
    if (altHeld)
        return;
    altHeld = TRUE;
    altKeyTick = GetTickCount();
    const BOOL wasOpen = menuOpen;
    if (const ActionRow *next = NextAvailableRow())
        SelectAction(next->action, next->customId, manager);
    if (wasOpen && manager->action == eCombatAction::CANCEL)
        OpenMenu(TRUE);
    Refresh();
}

BOOL SwitcherDlgPanel::ButtonContains(const INT screenX, const INT screenY) const
{
    if (!actionSwitchButton || !actionSwitchButton->IsVisible())
        return FALSE;
    const INT x = actionSwitchButton->GetAbsoluteX(), y = actionSwitchButton->GetAbsoluteY();
    return screenX >= x && screenX < x + buttonWidth && screenY >= y && screenY < y + kButtonHeight;
}

BOOL SwitcherDlgPanel::MenuContains(const INT screenX, const INT screenY, INT &x, INT &y) const
{
    if (!menuOpen || !menu.item)
        return FALSE;
    x = screenX - menu.item->GetAbsoluteX();
    y = screenY - menu.item->GetAbsoluteY();
    return x >= 0 && y >= 0 && x < ActionMenu::WIDTH && y < menu.height;
}

BOOL SwitcherDlgPanel::HandleMenuMessage(H3CombatManager *manager, H3Msg *msg)
{
    INT screenX = 0, screenY = 0;
    H3POINT::GetCursorPosition(screenX, screenY);
    INT x = 0, y = 0;
    const BOOL inside = MenuContains(screenX, screenY, x, y);
    const INT row = inside ? menu.RowAt(x, y) : -1;
    const INT optionHit = inside && row < 0 ? menu.OptionAt(x, y) : -1;

    if (msg->IsMouseOver())
    {
        if (row != hoveredRow || optionHit != hoveredOption)
        {
            hoveredRow = row;
            hoveredOption = optionHit;
            menuNeedsRender = TRUE;
            UpdateMenuLayout();
            Draw();
            if (menu.item)
                menu.item->Refresh();
        }
        if (!inside)
            return FALSE;
        if (row >= 0)
            ShowRowHint(row);
        else if (optionHit >= 0)
            ShowStatus(optionHit == 0
                           ? Text("menu.option_current_hint", "The button shows the action the stack has now.")
                           : Text("menu.option_next_hint", "The button shows the action ALT switches to."));
        else
            ShowStatus(Text("menu.status", "Choose the stack's action."));
        P_MouseManager->SetCursor(kCursorArrowFrame, kCursorCombat);
        return TRUE;
    }
    if (msg->command != eMsgCommand::MOUSE_BUTTON)
        return FALSE;
    if (msg->subtype == eMsgSubtype::RBUTTON_DOWN)
    {
        if (!inside)
            return FALSE;
        if (row >= 0 || optionHit >= 0)
        {
            H3Messagebox::RMB(
                row >= 0 ? ActionText(&rows[row], true, currentStack)
                         : Text("menu.option_rmc", "{Button picture}\n\nCurrent: the button shows the action the stack "
                                                   "has now.\nNext: it shows the action ALT switches to, as in WoG.\n\n"
                                                   "The choice is kept for every battle."));
            manager->mouseCoord = -1;
            RefreshInput();
        }
        return TRUE;
    }
    if (msg->subtype != eMsgSubtype::LBUTTON_DOWN && msg->subtype != eMsgSubtype::LBUTTON_CLICK)
        return FALSE;
    if (inside)
    {
        if (msg->subtype == eMsgSubtype::LBUTTON_DOWN && row >= 0)
        {
            if (rows[row].enabled)
                SelectAction(rows[row].action, rows[row].customId, manager);
            else
                ShowRowHint(row);
        }
        else if (msg->subtype == eMsgSubtype::LBUTTON_DOWN && optionHit >= 0 &&
                 option::ButtonShowsNext() != (optionHit == 1))
        {
            // Saved at once (Runtime\mv_stack_actions.ini); the list stays open, redrawn with the new choice.
            option::SetButtonShowsNext(optionHit == 1);
            menuNeedsRender = TRUE;
            buttonNeedsRedraw = TRUE;
            UpdateButtonStates();
            Draw();
            if (menu.item)
                menu.item->Refresh();
            Refresh();
        }
        return TRUE;
    }
    if (ButtonContains(screenX, screenY))
        return FALSE; // the button closes the list itself
    if (msg->subtype == eMsgSubtype::LBUTTON_DOWN)
    {
        OpenMenu(FALSE);
        Refresh();
    }
    return TRUE;
}

BOOL SwitcherDlgPanel::HandleBreathMessage(H3CombatManager *manager, H3Msg *msg)
{
    // Battlefield clicks come as item 0 or 1 (0x474BC0); bar buttons have their own ids.
    if (msg->command != eMsgCommand::MOUSE_BUTTON || msg->itemId < 0 || msg->itemId > 1)
        return FALSE;
    const INT hex = HexUnderMouse(manager);
    const bool onField = OnField(hex);
    if (msg->subtype == eMsgSubtype::RBUTTON_DOWN)
    {
        if (!onField)
            return FALSE;
        // As the mod's ERM did: a right-click on the battlefield leaves the breath mode.
        SelectBase(manager);
        return TRUE;
    }
    if (msg->subtype != eMsgSubtype::LBUTTON_DOWN)
        return FALSE;
    if (onField)
    {
        // A target: the action is set and the combat loop processes it. Not a target: nothing happens (X cursor).
        breath::IssueAction(manager, manager->activeStack, hex);
        return TRUE;
    }
    return FALSE;
}

// The area shot mode. On the battlefield the mouse aims (hit area shading and outlines, arrow / broken arrow
// cursor, the area shot text and !?FU(OnAreaShotHint)) and a left click shoots. The game's own mouse handling is
// left out there: it draws its hover shade on every move (0x493A20), which wiped the hit area at once. A right-click
// on a creature opens its information as the game does (0x468440, the game's battle creature window). The bottom
// bar, keys and everything off the battlefield stay the game's.
BOOL SwitcherDlgPanel::HandleAreaMessage(H3CombatManager *manager, H3Msg *msg)
{
    const INT hex = HexUnderMouse(manager);
    const bool onField = OnField(hex);
    if (msg->IsMouseOver())
    {
        if (onField)
        {
            aoe::Hover(manager, hex, false);
            return TRUE;
        }
        aoe::Leave(manager);
        return FALSE;
    }
    if (msg->command != eMsgCommand::MOUSE_BUTTON || msg->itemId < 0 || msg->itemId > 1 || !onField)
        return FALSE;
    if (msg->subtype == eMsgSubtype::RBUTTON_DOWN)
    {
        H3CombatCreature *creature = LiveStackAt(manager, hex);
        if (!creature)
            return FALSE;
        THISCALL_3(void, 0x468440, manager, creature, 1);
        // The window closed: the aim on this hex is drawn again at the next move.
        aoe::Hover(manager, hex, true);
        return TRUE;
    }
    // The press shoots; its release is not the game's either. A hex the shot cannot go to: nothing happens.
    if (msg->subtype == eMsgSubtype::LBUTTON_DOWN)
        aoe::Fire(manager, hex);
    return msg->subtype == eMsgSubtype::LBUTTON_DOWN || msg->subtype == eMsgSubtype::LBUTTON_CLICK;
}

// Magic arrow and ERM rows: a left click on the battlefield goes to !?FU(MVA_OnActionClick) first.
//   x1 stack, x2 action (9 magic arrow, 10 ERM row), x3 id of the ERM row, x4 hex, x5 stack on the hex (-1 none)
//   x6 (set by the script): 0 the game handles the click as usual, 1 done (the turn goes on),
//                            2 done and the stack's turn ends (it stands still: the breath ERM's "BG:A2 D0")
BOOL SwitcherDlgPanel::HandleErmModeMessage(H3CombatManager *manager, H3Msg *msg)
{
    if (msg->command != eMsgCommand::MOUSE_BUTTON || msg->subtype != eMsgSubtype::LBUTTON_DOWN ||
        msg->itemId < 0 || msg->itemId > 1)
        return FALSE;
    const INT hex = HexUnderMouse(manager);
    if (!OnField(hex))
        return FALSE;
    const INT function = source::ErmFunctionId("MVA_OnActionClick");
    H3CombatCreature *stack = manager->activeStack;
    if (function <= 0 || !stack)
        return FALSE;
    H3CombatCreature *target = LiveStackAt(manager, hex);
    const INT args[6] = {stack->Index(), static_cast<INT>(selectedAction), GetSelectedCustom(), hex,
                         target ? target->Index() : -1, 0};
    INT results[16] = {};
    if (!source::CallErm(function, args, 6, results))
        return FALSE;
    // The script may have changed the battle: only go on while it is still this stack's turn.
    if (instance != this || !CanInteract(manager) || manager->activeStack != stack)
        return TRUE;
    switch (results[5])
    {
    case 1:
        actionsNeedRefresh = TRUE;
        modeHintHex = -1;
        return TRUE;
    case 2:
        passTurnPending = TRUE;
        manager->action = eCombatAction::WALK;
        manager->actionParameter = -1;
        manager->actionTarget = 0;
        manager->actionParameter2 = -1;
        return TRUE;
    default:
        return FALSE;
    }
}

void SwitcherDlgPanel::ShowModeHint(H3CombatManager *manager, H3CombatCreature *stack, INT hex,
                                    H3CombatCreature *target)
{
    std::string text;
    const bool enemy = target && target->side != stack->side;
    const bool magicArrow = selectedAction == eAction::MAGIC_ARROW;
    const magical::State m = magicArrow ? magical::For(stack) : magical::State{};
    INT damage = 0, kills = 0;
    if (magicArrow && enemy)
    {
        damage = MagicArrowDamage(manager, stack, target, m.level);
        kills = KillsBy(target, damage);
    }
    // !?FU(MVA_OnActionHint): x1 stack, x2 action, x3 id of the ERM row, x4 hex, x5 stack on the hex (-1 none),
    // x6 / x7 the magic arrow's damage / kills as the plugin reckons them (the script may set its own numbers).
    // The script replaces the whole text with !!SN:W^MVA_Hint^/^text^; (left empty: the plugin's text).
    std::string replaced;
    const INT function = source::ErmFunctionId("MVA_OnActionHint");
    if (function > 0 && Era::SetAssocVarStrValue && Era::GetAssocVarStrValue)
    {
        Era::SetAssocVarStrValue("MVA_Hint", "");
        const INT args[7] = {stack->Index(), static_cast<INT>(selectedAction), GetSelectedCustom(), hex,
                             target ? target->Index() : -1, damage, kills};
        INT results[16] = {};
        if (source::CallErm(function, args, 7, results) && magicArrow && enemy)
        {
            damage = (std::max)(results[5], 0);
            kills = (std::max)(results[6], 0);
        }
        Era::era_str value = Era::GetAssocVarStrValue("MVA_Hint");
        if (value && value[0])
            replaced = value;
        if (value && Era::MemFree)
            Era::MemFree(value);
        Era::SetAssocVarStrValue("MVA_Hint", "");
    }
    if (!replaced.empty())
        text = replaced;
    else if (magicArrow)
    {
        // The mod's .ert text (magical.hint_ert, 202688): %Y20 cost, %Y26 creatures in the target stack, %Z-1 their
        // name, %Y18 damage, %Y24 kills; the older %Y1 cost, %Y2 Magical left, %Z1 name stay as well.
        ErtValues v;
        v.Set("Y1", m.cost);
        v.Set("Y2", m.duration);
        v.Set("Y20", m.cost);
        v.Set("Y21", m.duration);
        if (target)
        {
            v.Set("Z1", CreatureName(target, target->numberAlive));
            v.Set("Z-1", CreatureName(target, target->numberAlive));
            v.Set("Y26", target->numberAlive);
        }
        v.Set("Y18", damage);
        v.Set("Y24", kills);
        text = enemy ? FormatErt(ErtTemplate("magical.hint_ert", 202688, "magical.hint_target",
                                             "Magic arrow at %Y26 %Z-1 (uses %Y20 of Magical): damage %Y18, kills "
                                             "%Y24.")
                                     .c_str(),
                                 v)
                     : FormatErt(Text("magical.hint", "Choose an enemy stack for the magic arrow (uses %Y1 of %Y2 "
                                                      "turns of Magical)."),
                                 v);
    }
    else if (const ActionRow *row = SelectedRow())
        text = row->hint;
    if (!text.empty())
        ShowStatus(text.c_str());
}

void SwitcherDlgPanel::AfterMouseOver(H3CombatManager *manager)
{
    H3CombatCreature *stack = manager->activeStack;
    // The game wrote its text for this hex again (and !?MM0 ran): a mode's own text is written again too.
    const bool rebuilt = hintRebuilt != FALSE;
    hintRebuilt = FALSE;
    if (!stack || !manager->dlg)
        return;
    const INT hex = HexUnderMouse(manager);
    const bool onField = OnField(hex);
    // The area shot mode aims in HandleAreaMessage (the game's mouse handling is left out on the battlefield).
    if (selectedAction == eAction::AREA_SHOT)
        return;
    if (selectedAction == eAction::BREATH)
    {
        if (!onField)
        {
            breathHintHex = -1;
            return;
        }
        // As the mod's ERM did: its breath cursor (CRCOMBAT.def frame 20) on a target, X elsewhere.
        const bool target = breath::PlanFor(manager, stack, hex).kind != breath::PlanKind::NONE;
        if (hex != breathHintHex || rebuilt)
        {
            breathHintHex = hex;
            breath::ShowHint(manager, stack, hex);
        }
        SetCombatCursor(target ? CURSOR_BREATH : CURSOR_FORBIDDEN);
        return;
    }
    // The magic arrow over a body / an empty hex where this resurrector can raise or repair (the game's spell
    // cursor came through, Y_CanCast): the raising's own cursor and text below, not the arrow's X and text.
    const bool raisingHere = selectedAction == eAction::MAGIC_ARROW && onField && manager->moveType == 20 && raises &&
                             !LiveStackAt(manager, hex);
    if (raisingHere)
        modeHintHex = -1; // the arrow's text comes back when the mouse leaves the body
    if ((selectedAction == eAction::MAGIC_ARROW || selectedAction == eAction::CUSTOM) && !raisingHere)
    {
        if (!onField)
        {
            modeHintHex = -1;
            return;
        }
        const INT flags = ModeFlags();
        H3CombatCreature *target = LiveStackAt(manager, hex);
        const bool enemy = target && target->side != stack->side;
        if ((flags & modeflag::AIM_ENEMY) && !enemy)
            SetCombatCursor(CURSOR_FORBIDDEN);
        else if ((flags & modeflag::AIM_ENEMY) && selectedAction == eAction::MAGIC_ARROW)
            // The magic hand (the spell cursor, CRSPELL.def frame 0, as !!UN:R5/3/0); json magical.cursor_type /
            // cursor_frame for another one.
            P_MouseManager->SetCursor(JsonInt("magical.cursor_frame", 0), JsonInt("magical.cursor_type", 3));
        else if (flags & modeflag::AIM_ENEMY)
            SetCombatCursor(CURSOR_SHOOT);
        if ((flags & modeflag::KEEP_HINT) && (hex != modeHintHex || rebuilt))
        {
            modeHintHex = hex;
            ShowModeHint(manager, stack, hex, target);
        }
        return;
    }
    // A unit that cannot attack, the mouse on an enemy it could have hit: the text set in the Lang json
    // (no_attack.hint_ert: an .ert number, 202291 = z202291; no_attack.hint when there is no such string).
    if (noAttack)
    {
        if (onField && hex == blockedAttackHex)
        {
            if (hex != noAttackHintHex || rebuilt)
            {
                noAttackHintHex = hex;
                // %Z-3 this stack's name, %Y3 its creatures; %Z-1 / %Y1 the enemy under the mouse.
                H3CombatCreature *enemy = LiveStackAt(manager, hex);
                ErtValues v;
                v.Set("Z-3", CreatureName(stack, stack->numberAlive));
                v.Set("Y3", stack->numberAlive);
                v.Set("Z-1", CreatureName(enemy, enemy ? enemy->numberAlive : 0));
                v.Set("Y1", enemy ? enemy->numberAlive : 0);
                const std::string format = ErtTemplate("no_attack.hint_ert", 202291, "no_attack.hint",
                                                       "{~Pink}%Z-3 cannot attack directly.{~}");
                ShowStatus(FormatErt(format.c_str(), v).c_str());
            }
        }
        else
            noAttackHintHex = -1;
    }
    // Raising the dead (the spell cursor of a resurrector in the ordinary modes): the mod's .ert texts, and for a
    // broken war machine (Combat_MvStackAbility's repair) a wrench instead of the resurrection cursor. 0x5A3FD0 gives
    // the body the resurrection would raise there (MSA's choice when it is on).
    if (onField && hex != debugHex && source::DebugEnabled())
    {
        debugHex = hex;
        H3CombatCreature *there = LiveStackAt(manager, hex);
        source::DebugLog("mouse: stack %d (type %d) action %d, hex %d, cursor %d, %s, raises %d",
                         stack->Index(), stack->type, static_cast<INT>(selectedAction), hex, manager->moveType,
                         there ? (there->side == stack->side ? "ally" : "enemy") : "no living stack", raises);
    }
    if (onField && manager->moveType == 20 && raises)
    {
        H3CombatCreature *body = THISCALL_4(H3CombatCreature *, 0x5A3FD0, manager, stack->side, hex, 1);
        if (body && IsWarMachine(body) && CombatCursorHas(CURSOR_REPAIR))
            SetCombatCursor(CURSOR_REPAIR);
        if (body && (hex != raiseHintHex || rebuilt))
        {
            raiseHintHex = hex;
            ShowRaiseHint(manager, stack, body);
        }
        else if (!body)
            raiseHintHex = -1;
    }
    else
        raiseHintHex = -1;
}

// The texts of the mod for raising (the Lang json's resurrect_hint: .ert numbers):
//   202260 living creatures: %Z-2 the body's name, %Y9 hit points brought back, %Y19 creatures brought back
//   202263 undead and other creatures that are not alive: the same
//   202211 war machines (repair): %Z-2 the name, %Y8 the hit points the repair can give back at most
// %Z-1 / %Y7 are the resurrecting stack's name and creatures. Brought back: the stack's healing (creatures x hit points
// per creature: Combat_MvStackAbility's setting, the Archangels' 100) up to what the body has lost; creatures: as the
// game (and MSA) count them (0x447050).
void SwitcherDlgPanel::ShowRaiseHint(H3CombatManager *manager, H3CombatCreature *stack, H3CombatCreature *body)
{
    const INT creatures = (std::max)(THISCALL_2(INT, 0x447050, stack, body), 0);
    const INT64 heal = INT64((std::max)(stack->numberAlive, 0)) * source::ResurrectHitPoints(stack);
    const INT hp = body->info.hitPoints > 0 ? body->info.hitPoints : 1;
    const INT start = (std::max)(body->numberAtStart, body->numberAlive);
    const INT64 now = body->numberAlive > 0 ? INT64(body->numberAlive) * hp - body->healthLost : 0;
    const INT64 lost = (std::max)(INT64(start) * hp - now, INT64(0));
    const INT back = static_cast<INT>((std::min)(heal, lost));
    if (back <= 0 && creatures <= 0)
        return;
    const bool machine = IsWarMachine(body);
    const bool living = body->info.alive != 0;
    ErtValues v;
    v.Set("Z-2", CreatureName(body, creatures > 0 ? creatures : 1));
    v.Set("Y8", back);
    v.Set("Y9", back);
    v.Set("Y19", creatures);
    v.Set("Z-1", CreatureName(stack, stack->numberAlive));
    v.Set("Y7", stack->numberAlive);
    const std::string format =
        machine  ? ErtTemplate("resurrect_hint.repair_ert", 202211, "resurrect_hint.repair",
                               "Repair %Z-2. ({~Aqua}hit points it can get back: %Y8{~})")
        : living ? ErtTemplate("resurrect_hint.living_ert", 202260, "resurrect_hint.living",
                               "Resurrect %Z-2. ({~Aqua}hit points: %Y9, creatures: %Y19{~})")
                 : ErtTemplate("resurrect_hint.undead_ert", 202263, "resurrect_hint.undead",
                               "Raise %Z-2. ({~Aqua}hit points: %Y9, creatures: %Y19{~})");
    ShowStatus(FormatErt(format.c_str(), v).c_str());
    (void)manager;
}

void SwitcherDlgPanel::Refresh()
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (CanInteract(manager))
    {
        if (battlefieldNeedsRedraw)
        {
            // Rebuild only when the list changes, including erasing it on close.
            battlefieldNeedsRedraw = FALSE;
            manager->Refresh();
        }
        if (buttonNeedsRedraw && actionSwitchButton)
        {
            buttonNeedsRedraw = FALSE;
            if (actionSwitchButton->IsVisible())
            {
                actionSwitchButton->Draw();
                actionSwitchButton->Refresh();
            }
            else
                bottomPanel->Redraw(); // Restore the native background under a hidden button.
        }
    }
}

void SwitcherDlgPanel::Draw()
{
    // Battlefield frames never overwrite the main button on the bottom panel.
    // Only the open list needs to be restored after a native battlefield copy.
    H3CombatManager *manager = P_CombatManager->Get();
    if (!menuOpen || !CanInteract(manager) || currentStack != manager->activeStack || currentTurn != manager->turn)
        return;
    if (menuNeedsRender)
        UpdateMenuLayout();
    if (menu.item && menu.item->GetPcx())
        menu.item->Draw();
}

void __stdcall SwitcherDlgPanel::H3CombatDlg_DrawBattlefield(HiHook *h, H3CombatDlg *dlg, BOOL redraw)
{
    if (!instance || instance->dialog != dlg || !instance->menuOpen || !ActionSwitcher::Get().IsEnabled() ||
        !instance->CanInteract(P_CombatManager->Get()))
    {
        // Preserve the native redraw area during actions and automatic combat.
        THISCALL_2(void, h->GetDefaultFunc(), dlg, redraw);
        return;
    }
    THISCALL_2(void, h->GetDefaultFunc(), dlg, FALSE);
    // This call draws the completed battlefield, after animation/background copies.
    instance->Draw();
    if (redraw)
        P_WindowManager->H3Redraw(dlg->GetX(), dlg->GetY(), dlg->GetWidth(), instance->bottomPanel->GetY());
}

INT __fastcall SwitcherDlgPanel::SwitchPanelButtonProcedure(H3Msg *msg)
{
    if (instance && msg && msg->IsLeftClick() && ActionSwitcher::Get().IsEnabled() &&
        instance->CanInteract(P_CombatManager->Get()))
    {
        instance->pendingButton = msg->itemId;
        // The ALT hotkey's click carries the key's modifier.
        instance->pendingFromAlt = (static_cast<INT>(msg->flags) & 32) != 0;
    }
    return 0;
}

INT __stdcall SwitcherDlgPanel::H3CombatDlg_Procedure(HiHook *h, H3CombatManager *manager, H3Msg *msg)
{
    if (!instance || !manager || !msg || manager->dlg != instance->dialog || !ActionSwitcher::Get().IsEnabled())
        return THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);

    SwitcherDlgPanel &panel = *instance;
    const DWORD now = GetTickCount();
    if (AltDown())
        altSeenTick = now;
    else if (altHeld)
    {
        // A hotkey "click" that comes with the release of this press is the same press.
        altHeld = FALSE;
        altKeyTick = now;
    }
    if (!panel.CanInteract(manager))
    {
        aoe::ResetTargeting(manager);
        if (panel.menuOpen)
        {
            panel.menuOpen = FALSE;
            panel.UpdateButtonStates();
        }
        if (!panel.IsEligibleForCurrentPlayer(manager))
            panel.UpdateButtonStates();
        panel.pendingButton = -1;
        panel.actionsNeedRefresh = TRUE;
        return THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);
    }
    if (panel.actionsNeedRefresh || panel.currentStack != manager->activeStack || panel.currentTurn != manager->turn)
        panel.InitNewStackAttackType();
    if (panel.shadingNeedsRegen)
    {
        // The turn started in a stand-still mode (magic arrow): no movement range.
        panel.RegenerateShading(manager);
        panel.Refresh();
    }
    if (panel.actionChangedPending)
        panel.FlushActionChanged();
    if (instance != &panel || !panel.CanInteract(manager) || panel.currentStack != manager->activeStack)
        return THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);
    const BOOL switchable = panel.Switchable();

    INT mouseX = 0, mouseY = 0;
    H3POINT::GetCursorPosition(mouseX, mouseY);

    if (msg->IsKeyDown())
    {
        const INT key = msg->GetKey();
        INT index = -1;
        if (key == eVKey::H3VK_ALT)
        {
            // ALT: the next usable mode in list order, at once, without the list.
            panel.pendingButton = -1;
            if (switchable)
            {
                panel.CycleByAlt(manager);
                return TRUE;
            }
            // Nothing to switch to: the key is the game's (and HD's) as before.
            if (!altHeld)
            {
                altHeld = TRUE;
                altKeyTick = now;
            }
        }
        if (key == eVKey::H3VK_G)
        {
            // G turns the area shot (or the breath in place) on and off, as before.
            for (eAction mode : {eAction::AREA_SHOT, eAction::BREATH})
            {
                const ActionRow *row = panel.FindRow(mode);
                if (!row || !row->enabled)
                    continue;
                panel.pendingButton = -1;
                if (panel.selectedAction == mode)
                    panel.SelectBase(manager);
                else
                    panel.SelectAction(mode, 0, manager);
                return TRUE;
            }
        }
        if (key == eVKey::H3VK_F)
        {
            // F casts the creature spell (Combat_MvStackAbility, the game): the spell mode first, then the game's F.
            const ActionRow *cast = panel.FindRow(eAction::CAST);
            if (cast && cast->enabled && panel.selectedAction != eAction::CAST)
                panel.SelectAction(eAction::CAST, 0, manager);
        }
        if (key == eVKey::H3VK_ESCAPE)
        {
            if (panel.menuOpen)
            {
                panel.OpenMenu(FALSE);
                panel.Refresh();
                return TRUE;
            }
            const ActionRow *base = panel.BaseRow();
            if (IsSpecialMode(panel.selectedAction) && base && !base->Is(panel.selectedAction, panel.selectedCustom))
            {
                panel.SelectBase(manager);
                return TRUE;
            }
        }
        if (panel.menuOpen && IsDigitKey(key, index))
        {
            if (index < static_cast<INT>(panel.rows.size()))
            {
                if (panel.rows[index].enabled)
                    panel.SelectAction(panel.rows[index].action, panel.rows[index].customId, manager);
                else
                    panel.ShowRowHint(index);
            }
            return TRUE;
        }
    }
    if (switchable && panel.menuOpen && panel.HandleMenuMessage(manager, msg))
        return TRUE;
    switch (panel.selectedAction)
    {
    case eAction::BREATH:
        if (panel.HandleBreathMessage(manager, msg))
            return TRUE;
        break;
    case eAction::AREA_SHOT:
        if (panel.HandleAreaMessage(manager, msg))
            return TRUE;
        break;
    case eAction::MAGIC_ARROW:
    case eAction::CUSTOM:
        if (panel.HandleErmModeMessage(manager, msg))
            return TRUE;
        break;
    default:
        break;
    }

    if (msg->IsRightClick() && msg->itemId == BUTTON_ID && panel.actionSwitchButton &&
        panel.actionSwitchButton->IsVisible() && panel.actionSwitchButton->GetRightClickHint())
    {
        panel.pendingButton = -1;
        H3Messagebox::RMB(panel.actionSwitchButton->GetRightClickHint());
        manager->mouseCoord = -1;
        RefreshInput();
        return TRUE;
    }
    // Custom callbacks queue clicks during native dialog dispatch. Also handle the
    // original click directly when it reaches the combat procedure first.
    const int buttonId = panel.pendingButton >= 0 ? panel.pendingButton : (msg->IsLeftClick() ? msg->itemId : -1);
    const BOOL fromAltFlag = panel.pendingFromAlt || (msg->IsLeftClick() && (static_cast<INT>(msg->flags) & 32));
    panel.pendingButton = -1;
    panel.pendingFromAlt = FALSE;
    if (buttonId == BUTTON_ID)
    {
        // A mouse click has the mouse on the button and no ALT about it; anything else is the ALT hotkey's click.
        const bool altClick = fromAltFlag || AltDown() || now - altSeenTick < kAltRepeatMs ||
                              now - altKeyTick < kAltRepeatMs || !panel.ButtonContains(mouseX, mouseY);
        if (altClick)
        {
            // The ALT hotkey: switch at once (the list never opens for ALT). A press already used is not used again.
            if (switchable && now - altKeyTick >= kAltRepeatMs)
                panel.CycleByAlt(manager);
            return TRUE;
        }
        if (!switchable)
        {
            panel.ShowFixedMessage();
            return TRUE;
        }
        panel.OpenMenu(!panel.menuOpen);
        panel.Refresh();
        return TRUE;
    }
    panel.Refresh();
    const INT result = THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);
    // The game has set its cursor and hint for the hex under the mouse; some modes replace them.
    if (msg->IsMouseOver() && instance == &panel && panel.CanInteract(manager))
        panel.AfterMouseOver(manager);
    return result;
}

INT __stdcall SwitcherDlgPanel::H3CombatManager_ProcessAction(HiHook *h, H3CombatManager *manager, H3Msg *msg,
                                                            INT argument)
{
    ++actionDepth;
    aoe::ResetTargeting(manager);
    if (instance && instance->dialog == manager->dlg)
    {
        // Native action drawing erases the list. Do not refresh it ourselves.
        instance->menuOpen = FALSE;
        instance->pendingButton = -1;
        instance->battlefieldNeedsRedraw = FALSE;
        if (instance->menu.item)
            instance->menu.item->HideDeactivate();
    }
    breath::BeforeAction(manager);
    const INT result = THISCALL_3(INT, h->GetDefaultFunc(), manager, msg, argument);
    breath::AfterAction(manager);
    --actionDepth;
    if (instance && instance->dialog == manager->dlg)
    {
        instance->actionsNeedRefresh = TRUE;
        instance->passTurnPending = FALSE;
    }
    return result;
}

_LHF_(SwitcherDlgPanel::H3CombatManager_GetControl)
{
    if (instance && ActionSwitcher::Get().IsEnabled())
    {
        instance->InitNewStackAttackType();
        if (actionDepth)
            return EXEC_DEFAULT;
        instance->menuOpen = FALSE;
        if (instance->menu.item)
            instance->menu.item->HideDeactivate();
        aoe::ResetTargeting(P_CombatManager->Get());
        instance->pendingButton = -1;
        instance->passTurnPending = FALSE;
        altHeld = FALSE;
        // Native control transfer draws the complete bottom panel once afterwards.
        instance->buttonNeedsRedraw = FALSE;
        instance->battlefieldNeedsRedraw = FALSE;
    }
    return EXEC_DEFAULT;
}

ActionSwitcher::ActionSwitcher() : IGamePatch(_PI)
{
    CreatePatches();
}

BOOL ActionSwitcher::SetActionDeterminationCallback(const INT functionId)
{
    if (functionId < 0)
        return FALSE;
    actionDeterminationCallback = functionId;
    if (switcherDlgPanel)
        switcherDlgPanel->actionsNeedRefresh = TRUE;
    return TRUE;
}

void ActionSwitcher::DetermineStackActions(H3CombatCreature *stack, StackActionOptions &options)
{
    const INT callback = actionDeterminationCallback;
    if (!callback || !stack || !Era::GetArgXVars || !Era::GetRetXVars || !Era::FireErmEvent)
        return;

    // x1 = stack ID, x2 = current owner hero. x3..x10 are boolean capabilities,
    // not action IDs/counts: melee, shoot, area, enemy/ally/hex spell, return, breath in place.
    const StackActionOptions physical = options;
    auto arguments = *Era::GetArgXVars();
    auto results = *Era::GetRetXVars();
    std::array<INT, 16> savedArguments;
    std::array<INT, 16> savedResults;
    std::copy(arguments, arguments + 16, savedArguments.begin());
    std::copy(results, results + 16, savedResults.begin());
    std::fill(arguments, arguments + 16, 0);
    arguments[0] = stack->Index();
    const H3Hero *hero = stack->GetOwner();
    arguments[1] = hero ? hero->id : -1;
    arguments[2] = options.melee;
    arguments[3] = options.shoot;
    arguments[4] = options.areaShot;
    arguments[5] = options.castEnemy;
    arguments[6] = options.castAlly;
    arguments[7] = options.castHex;
    arguments[8] = options.attackReturn;
    arguments[9] = options.breath;
    std::copy(arguments, arguments + 16, results);
    Era::FireErmEvent(callback);

    std::array<INT, 16> returned;
    std::copy(results, results + 16, returned.begin());
    std::copy(savedArguments.begin(), savedArguments.end(), arguments);
    std::copy(savedResults.begin(), savedResults.end(), results);

    // A flag can permit a native capability, not create a spell/shooting ability.
    options.melee = physical.melee && returned[2] != 0;
    options.shoot = physical.shoot && returned[3] != 0;
    options.areaShot = physical.areaShot && returned[4] != 0;
    options.castEnemy = physical.castEnemy && returned[5] != 0;
    options.castAlly = physical.castAlly && returned[6] != 0;
    options.castHex = physical.castHex && returned[7] != 0;
    options.attackReturn = physical.attackReturn && returned[8] != 0;
    options.breath = physical.breath && returned[9] != 0;
}

const SwitcherDlgPanel *ActionSwitcher::ActivePanel(const H3CombatCreature *stack) const
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!state || !switcherDlgPanel || !manager || !manager->dlg || manager->dlg != switcherDlgPanel->dialog ||
        !switcherDlgPanel->IsActiveFor(stack))
        return nullptr;
    return switcherDlgPanel;
}

eAction ActionSwitcher::GetActiveAction(const H3CombatCreature *stack) const
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!state || !switcherDlgPanel || !manager || !manager->dlg || manager->dlg != switcherDlgPanel->dialog ||
        manager->activeStack != stack || switcherDlgPanel->currentStack != stack ||
        !switcherDlgPanel->IsEligibleForCurrentPlayer(manager))
        return eAction::NONE;
    return switcherDlgPanel->GetSelectedAction();
}

INT ActionSwitcher::GetActiveCustom(const H3CombatCreature *stack) const
{
    return GetActiveAction(stack) == eAction::CUSTOM ? switcherDlgPanel->GetSelectedCustom() : 0;
}

_LHF_(ActionSwitcher::Y_BattleMgr_WOG_HarpyReturn)
{
    ActionSwitcher &plugin = Get();
    if (plugin.GetActiveAction(reinterpret_cast<H3CombatCreature *>(c->ebx)) == eAction::NO_RETURN)
    {
        c->return_address = 0x75E0B4;
        return NO_EXEC_DEFAULT;
    }
    return EXEC_DEFAULT;
}

_LHF_(ActionSwitcher::Y_ExecuteMeleeCommand)
{
    H3CombatManager *manager = P_CombatManager->Get();
    const auto stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    if (instance && instance->IsEnabled() && manager && manager->currentMonSide >= 0 && manager->currentMonSide < 2 &&
        manager->currentMonIndex >= 0 && manager->currentMonIndex < 21 &&
        &manager->stacks[manager->currentMonSide][manager->currentMonIndex] == stack &&
        manager->action == eCombatAction::WALK_ATTACK)
    {
        // The command is sent by the game to both peers. Its melee path must not
        // fall back to shooting after movement, regardless of the local UI mode.
        // Preserve the shooter flag: doubleAttack still applies only to shots.
        // MakeAttack clears activeStack before this branch; use its stable IDs.
        c->return_address = 0x4458E2;
        return NO_EXEC_DEFAULT;
    }
    return EXEC_DEFAULT;
}

BOOL ActionSwitcher::CanShootNormally(const H3CombatCreature *stack)
{
    if (!stack)
        return FALSE;
    const int function = instance && instance->canShootHook ? instance->canShootHook->GetDefaultFunc() : 0x442610;
    return THISCALL_2(BOOL8, function, stack, 0);
}

INT ActionSwitcher::NativeSpeed(const H3CombatCreature *stack) const
{
    const int function = speedHook ? speedHook->GetDefaultFunc() : 0x4489F0;
    return THISCALL_1(INT, function, stack);
}

BOOL8 __stdcall ActionSwitcher::Y_CanShoot(HiHook *h, H3CombatCreature *stack, INT target)
{
    if (actionDepth || !instance)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, target);
    if (const SwitcherDlgPanel *panel = instance->ActivePanel(stack))
    {
        // Units that do not attack never shoot; the ERM determination's "no" holds; modes other than shooting
        // do not shoot.
        if (panel->noAttack)
            return FALSE;
        const eAction action = panel->selectedAction;
        if (action == eAction::AREA_SHOT ? panel->scriptBlocked.areaShot : panel->scriptBlocked.shoot)
            return FALSE;
        if (action == eAction::MELEE || action == eAction::MOVE || action == eAction::CAST ||
            action == eAction::RETURN || action == eAction::NO_RETURN || action == eAction::BREATH)
            return FALSE;
        if ((action == eAction::MAGIC_ARROW || action == eAction::CUSTOM) && (panel->ModeFlags() & modeflag::NO_SHOOT))
            return FALSE;
    }
    return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, target);
}

BOOL8 __stdcall ActionSwitcher::Y_CanCast(HiHook *h, H3CombatCreature *stack, INT hex)
{
    if (actionDepth || !instance)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, hex);
    // NONE: not the player's stack in its turn, or the plugin asking the game about anything (the game decides).
    // MOVE without a panel: the plugin asking the game about walking (no casting then).
    const eAction action = instance->GetActiveAction(stack);
    const SwitcherDlgPanel *panel = instance->ActivePanel(stack);
    if (action == eAction::NONE)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, hex);
    if (!panel)
        return FALSE;
    H3CombatCreature *target = hex >= 0 && hex < 187 ? P_CombatManager->squares[hex].GetCreature() : nullptr;
    const bool living = target && target->numberAlive > 0;
    const bool ally = living && target->GetSide() == stack->GetSide();
    // What the ERM determination took away stays away in every mode.
    if (hex >= 0 && hex < 187 &&
        (!living ? panel->scriptBlocked.castHex : ally ? panel->scriptBlocked.castAlly : panel->scriptBlocked.castEnemy))
        return FALSE;
    switch (action)
    {
    case eAction::CAST:
        break; // the creature spell mode: wherever the game allows
    case eAction::MAGIC_ARROW:
        // The magic arrow is shot only at living enemies: its "no creature spell" (flags 8) is about living
        // stacks. Raising the dead / repairing a war machine (a body or an empty hex) stays as in the ordinary
        // modes, so a resurrector under the Magical does not lose it.
        if ((panel->ModeFlags() & modeflag::NO_SPELL) && (living || !panel->raises))
            return FALSE;
        break;
    case eAction::CUSTOM:
        if (panel->ModeFlags() & modeflag::NO_SPELL)
            return FALSE;
        break;
    case eAction::AREA_SHOT:
    case eAction::BREATH:
        return FALSE;
    case eAction::MOVE:
        // The resurrector's "move" row walks onto corpses instead of raising them.
        if (!panel->noAttack)
            return FALSE;
        // fall through: a unit that cannot attack has "move" as its ordinary mode
    default:
        // The ordinary modes (attack, shoot, return/stay, catapult, first aid): spells on allies as in the game
        // (the spell cursor over the ally), the dead and empty hexes for a unit that raises the dead. Spells on
        // enemies belong to the creature spell row.
        if (living ? !ally : !panel->raises)
            return FALSE;
        break;
    }
    return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, hex);
}

INT __stdcall ActionSwitcher::Y_GetCursorAction(HiHook *h, H3CombatManager *manager, INT hex)
{
    const int cursor = THISCALL_2(INT, h->GetDefaultFunc(), manager, hex);
    if (!instance)
        return cursor;
    const eAction action = instance->GetActiveAction(manager->activeStack);
    // Native cursor values: 1 walk, 2 fly, 3/15 shoot, 7 melee, 20 creature spell, 22 move (teleport...).
    // Only the cursors a mode forbids are taken away; everything else (the hero and his spellbook, creature
    // information, the catapult's and the tent's cursors...) stays the game's in every mode.
    const bool melee = cursor == 7;
    const bool shoot = cursor == 3 || cursor == 15;
    const bool spell = cursor == 20;
    const bool movement = cursor == 1 || cursor == 2 || cursor == 22;
    SwitcherDlgPanel *panel = instance->ActivePanel(manager->activeStack) ? instance->switcherDlgPanel : nullptr;
    if (panel)
    {
        // Units that do not attack: no sword and no arrow anywhere on the battlefield. Where one was taken away
        // (an enemy within reach), the status bar says so (AfterMouseOver).
        if (panel->noAttack)
        {
            if (melee || shoot)
            {
                panel->blockedAttackHex = hex;
                return 0;
            }
            if (hex == panel->blockedAttackHex)
                panel->blockedAttackHex = -1;
        }
        if (melee && panel->scriptBlocked.melee)
            return 0;
        if (action == eAction::MAGIC_ARROW || action == eAction::CUSTOM)
        {
            const INT flags = panel->ModeFlags();
            // The magic arrow keeps the spell cursor of a resurrector on a body / an empty hex (Y_CanCast let only
            // that through): raising the dead and repairing are not the arrow's targets.
            const bool raising = action == eAction::MAGIC_ARROW && panel->raises && !LiveStackAt(manager, hex);
            if ((melee && (flags & modeflag::NO_MELEE)) || (shoot && (flags & modeflag::NO_SHOOT)) ||
                (spell && (flags & modeflag::NO_SPELL) && !raising))
                return 0;
        }
    }
    switch (action)
    {
    case eAction::MOVE:
        // Only walking: no attack. No spell either for the resurrector's "move" row (it walks onto corpses); a
        // unit that cannot attack has "move" as its ordinary mode, with its spells on allies (Y_CanCast).
        if (melee || shoot || (spell && !(panel && panel->noAttack)))
            return 0;
        break;
    case eAction::SHOOT:
        // Shooting mode keeps the stock shooter behaviour: shoot at enemies, walk to empty hexes, spells on allies.
        if (melee)
            return 0;
        break;
    case eAction::CAST:
        // The creature spell mode: no attack. Casting on a reachable corpse / empty hex wins over walking there.
        if (melee || shoot)
            return 0;
        if (movement && instance->switcherDlgPanel && instance->switcherDlgPanel->actionOptions.castHex)
            return 0;
        break;
    default:
        // Breath mode keeps the game's cursor type (the stack stands still, so it is an attack next to it or
        // nothing): the picture and the hint are set after the game's mouse handling (AfterMouseOver).
        break;
    }
    return cursor;
}

INT __stdcall ActionSwitcher::Y_GetStackSpeed(HiHook *h, H3CombatCreature *stack)
{
    // Stand-still modes (breath in place, area shot, magic arrow...): no movement range, no walking
    // (formerly !!BM:S0 in ERM).
    if (instance && instance->state && instance->switcherDlgPanel && instance->switcherDlgPanel->IsStandStillFor(stack))
        return 0;
    return THISCALL_1(INT, h->GetDefaultFunc(), stack);
}

void __stdcall ActionSwitcher::Y_MouseHint(HiHook *h, H3CombatManager *manager, INT cursor)
{
    // 0x4923C0 (combat, cursor type) writes the status-bar text for the hex under the mouse (manager->mouseCoord),
    // and WoG's !?MM0 runs inside it: it always runs, in every mode. The game calls it when the hex or the cursor
    // changes (the sword's direction too); a mode with its own text (breath, area shot, magic arrow...) writes it
    // again after the game's mouse handling.
    THISCALL_2(void, h->GetDefaultFunc(), manager, cursor);
    if (instance && instance->switcherDlgPanel)
        instance->switcherDlgPanel->hintRebuilt = TRUE;
}

H3CombatBottomPanel *__stdcall ActionSwitcher::Y_CreateBottomPanel(HiHook *h, H3CombatBottomPanel *panel,
                                                                  H3CombatDlg *dlg, INT argument)
{
    auto result = THISCALL_3(H3CombatBottomPanel *, h->GetDefaultFunc(), panel, dlg, argument);
    ActionSwitcher &plugin = Get();
    if (plugin.IsEnabled() && result)
    {
        // A panel left over from a battle whose bar was not destroyed: its dialog items are gone with that battle.
        if (plugin.switcherDlgPanel)
            plugin.switcherDlgPanel->menu.item = nullptr;
        delete plugin.switcherDlgPanel;
        plugin.switcherDlgPanel = new SwitcherDlgPanel(result);
    }
    return result;
}

void __stdcall ActionSwitcher::Y_DestroyBottomPanel(HiHook *h, H3CombatBottomPanel *panel)
{
    if (instance && instance->switcherDlgPanel && instance->switcherDlgPanel->bottomPanel == panel)
    {
        delete instance->switcherDlgPanel;
        instance->switcherDlgPanel = nullptr;
    }
    THISCALL_1(void, h->GetDefaultFunc(), panel);
}

void ActionSwitcher::CreatePatches() noexcept
{
    if (m_isInited)
        return;

    m_isInited = true;
    interfaceChangePatches.reserve(32);

    // Move and resize the stock combat controls to make room for the action button.
    // All buttons move to a 47 px pitch, so the art is loaded from narrower "q" copies of the stock DEFs.
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B3D9 + 1, 4));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B3D3 + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B3C9 + 1, (int)"icm003q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B2CF + 1, 51));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B2CB + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B2BF + 1, (int)"icm001q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B354 + 1, 98));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B34E + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B344 + 1, (int)"icm002q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B45E + 1, 145));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B458 + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B44E + 1, (int)"icm004q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46BC1F + 1, 192));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46BC8F + 1, 398));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46BC88 + 1, 188));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46BC7C + 1, (int)"icm012q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B807 + 1, 194));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B800 + 1, 390));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B87E + 1, 590));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B917 + 1, 590));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B4E6 + 1, 611));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B4E0 + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B4D6 + 1, (int)"icm005q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B56E + 1, 705));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B568 + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B55E + 1, (int)"icm006q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B5F6 + 1, 752));
    interfaceChangePatches.emplace_back(_PI->WriteByte(0x46B5F0 + 1, kStockButtonWidth));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x46B5E6 + 1, (int)"icm007q.def"));

    interfaceChangePatches.emplace_back(_PI->WriteDword(0x471ED9 + 1, 195));
    interfaceChangePatches.emplace_back(_PI->WriteDword(0x471ECF + 1, 390));

    _PI->WriteHiHook(0x46B160, THISCALL_, Y_CreateBottomPanel);
    _PI->WriteHiHook(0x46B700, THISCALL_, Y_DestroyBottomPanel);
    _PI->WriteHiHook(0x472DD0, THISCALL_, SwitcherDlgPanel::H3CombatDlg_DrawBattlefield);
    _PI->WriteHiHook(0x04746B0, THISCALL_, SwitcherDlgPanel::H3CombatDlg_Procedure);
    _PI->WriteHiHook(0x4786B0, THISCALL_, SwitcherDlgPanel::H3CombatManager_ProcessAction);
    _PI->WriteLoHook(0x477D98, SwitcherDlgPanel::H3CombatManager_GetControl);
    canShootHook = _PI->WriteHiHook(0x442610, THISCALL_, Y_CanShoot);
    _PI->WriteHiHook(0x4470F0, THISCALL_, Y_CanCast);
    _PI->WriteHiHook(0x4473E0, THISCALL_, Y_CanCast);
    _PI->WriteHiHook(0x475DC0, THISCALL_, Y_GetCursorAction);
    speedHook = _PI->WriteHiHook(0x4489F0, THISCALL_, Y_GetStackSpeed);
    _PI->WriteHiHook(0x4923C0, THISCALL_, Y_MouseHint); // never blocks the game's text (or !?MM0)
    _PI->WriteLoHook(0x445829, Y_ExecuteMeleeCommand);
    _PI->WriteLoHook(0x75E0E7, Y_BattleMgr_WOG_HarpyReturn);

    aoe::Install(_PI);
    aoe::SetEnabled(state != FALSE);
}

BOOL ActionSwitcher::SetPluginState(const bool enabled) noexcept
{
    if (P_CombatManager->dlg != nullptr || static_cast<BOOL>(enabled) == state)
        return FALSE;

    state = enabled;
    aoe::SetEnabled(enabled != FALSE);
    for (Patch *patch : interfaceChangePatches)
    {
        if (enabled)
            patch->Apply();
        else
            patch->Undo();
    }

    return TRUE;
}

ActionSwitcher &ActionSwitcher::Get()
{
    if (!instance)
        instance = new ActionSwitcher();
    return *instance;
}
} // namespace switcher
