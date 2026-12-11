#include "pch.h"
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
INT actionDepth = 0;
// Width actually used for the action button: the stock DEF is 44 px, the H2-style one is 46 px.
int buttonWidth = kButtonWidth;
BOOL altHeld = FALSE;
DWORD altKeyTick = 0; // when ALT last reached the combat procedure as a key

LPCSTR ActionText(eAction action, bool rightClick)
{
    struct Fallback
    {
        LPCSTR hint, description;
    };
    static const Fallback texts[] = {
        {"Default action: the game chooses as usual.",
         "{Default action}\n\nThe game chooses what the stack does, as it always has. Click the action button to open "
         "the list of the stack's actions, or press ALT to switch to the next one. The button always shows the "
         "current action. Every turn starts from the default action."},
        {"Melee attack.", "{Melee attack}\n\nAttack in melee instead of shooting or casting a creature spell."},
        {"Shoot.", "{Shoot}\n\nAn ordinary shot at an enemy stack. Ammo and the usual shooting limits apply."},
        {"Creature spell.",
         "{Creature spell}\n\nUse the creature's spell or ability. Spells on living targets still allow ordinary "
         "movement. For corpses within reach, the Move mode walks there without raising them."},
        {"Move without resurrecting.",
         "{Move}\n\nMove onto an allied corpse instead of raising it. Usable when the stack can raise the dead and "
         "can reach such a hex."},
        {"Attack and return.", "{Attack and return}\n\nReturn to the starting hex after attacking."},
        {"Attack and stay.", "{Attack and stay}\n\nStay next to the target after attacking."},
        {"Area shot: choose a hex (G).",
         "{Area shot}\n\nOpens the target picker (also G). Click a hex to shoot there; empty hexes and allies can be "
         "chosen too. ESC or a right-click cancels without using the turn. The centre hex and the six around it are "
         "hit. Uses one shot."},
        {"Breath in place: attack a stack up to two hexes away (G).",
         "{Breath in place}\n\nThe stack stays where it is and breathes on a stack up to two hexes away (also G; ESC or "
         "a right-click on the battlefield goes back to the default action). Next to the stack it is an ordinary "
         "attack. Two hexes away in a straight line with a stack in between, that stack is attacked and the breath "
         "goes on to the target; an ally in between does not strike back. Two hexes away with nothing in between, "
         "only the target is hit, and it cannot retaliate. Not available two hexes away in network battles."},
    };
    const INT index = static_cast<INT>(action);
    const Fallback &fallback = texts[index >= 0 && index < static_cast<INT>(eAction::COUNT) ? index : 0];
    char key[64];
    snprintf(key, sizeof(key), "%s.%s", rightClick ? "rmc" : "hint", ActionKey(action));
    return Text(key, rightClick ? fallback.description : fallback.hint);
}

bool IsWarMachine(const H3CombatCreature *stack)
{
    return stack->type >= eCreature::CATAPULT && stack->type <= eCreature::ARROW_TOWER;
}

// The original resource had actions 0..6, the first replacement 0..7. Copies of existing frames stand in for any
// action a supplied DEF does not have, so an older icmAltq.def still works.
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
        const eAction donor = action == eAction::AREA_SHOT ? eAction::SHOOT : eAction::MELEE;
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

void SetActionFrames(H3DlgCustomButton *button, eAction action)
{
    const int frame = static_cast<int>(action) * 3;
    H3LoadedDef *def = button->GetDef();
    if (def && def->groupsCount && def->groups[0] && static_cast<int>(def->groups[0]->count) > frame + 2)
    {
        button->SetFrame(frame);
        button->SetClickFrame(frame + 1);
        // Native drawing also uses disabled and selected frames. Its defaults
        // are 2 and 3; frame 3 would incorrectly show melee on a neutral button.
        IntAt(reinterpret_cast<INT>(button) + 0x3C) = frame + 2;
        IntAt(reinterpret_cast<INT>(button) + 0x40) = frame;
    }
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
    // for setups where the key itself does not reach the procedure (a hotkey click with ALT held is not a click).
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

BOOL SwitcherDlgPanel::IsBreathModeFor(const H3CombatCreature *stack) const
{
    H3CombatManager *manager = P_CombatManager->Get();
    return stack && GetSelectedAction() == eAction::BREATH && currentStack == stack && manager &&
           manager->activeStack == stack && IsEligibleForCurrentPlayer(manager);
}

BOOL SwitcherDlgPanel::HasRow(eAction action) const
{
    return FindRow(action) != nullptr;
}

const ActionRow *SwitcherDlgPanel::FindRow(eAction action) const
{
    for (const ActionRow &row : rows)
        if (row.action == action)
            return &row;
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
    const BOOL oldButtonVisible = actionSwitchButton && actionSwitchButton->IsVisible();
    actionsNeedRefresh = FALSE;
    rows.clear();
    actionOptions = StackActionOptions{};
    if (!IsEligibleForCurrentPlayer(manager))
    {
        currentStack = nullptr;
        selectedAction = eAction::NONE;
        buttonNeedsRedraw |= oldButtonVisible;
        battlefieldNeedsRedraw |= menuOpen;
        menuOpen = FALSE;
        UpdateButtonStates();
        return;
    }

    H3CombatCreature *stack = manager->activeStack;
    // A new turn of a stack always starts from the default action.
    const bool newTurn = currentStack != stack || currentTurn != manager->turn;
    currentStack = stack;
    currentTurn = manager->turn;

    bool hasShooting = false, hasArea = false, hasSpell = false, raises = false, hasReturn = false, hasBreath = false;
    checkingAvailability = TRUE;
    if (stack->numberAlive > 0 && !stack->activeSpellDuration[eSpell::BLIND] &&
        !stack->activeSpellDuration[eSpell::STONE] && !stack->activeSpellDuration[eSpell::PARALYZE])
    {
        // What the unit can do at all (rows), then what it can do now (enabled rows).
        const bool warMachine = IsWarMachine(stack);
        hasShooting = stack->info.shooter && stack->type != eCreature::CATAPULT;
        hasArea = aoe::HasAbility(stack);
        hasSpell = !warMachine && source::HasCreatureSpell(stack);
        raises = !warMachine && source::CanResurrect(stack);
        hasReturn = !warMachine && source::HasStrikeAndReturn(stack);
        hasBreath = breath::HasAbility(stack);

        actionOptions.melee = !warMachine;
        actionOptions.shoot = hasShooting && ActionSwitcher::CanShootNormally(stack);
        actionOptions.areaShot = aoe::IsAvailable(stack);
        actionOptions.attackReturn = hasReturn;
        actionOptions.breath = hasBreath;
        if (stack->info.spellCharges > 0)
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
    }
    const StackActionOptions physical = actionOptions;
    ActionSwitcher::Get().DetermineStackActions(stack, actionOptions);
    checkingAvailability = FALSE;

    LPCSTR disabledByScript = Text("reason.disabled", "Not allowed now");
    auto reasonFor = [&](BOOL allowed, BOOL physicallyAllowed, LPCSTR why) -> LPCSTR {
        return allowed ? nullptr : physicallyAllowed ? disabledByScript : why;
    };
    rows.push_back(ActionRow{eAction::NONE, TRUE, nullptr});
    if (actionOptions.melee || physical.melee)
    {
        if (hasReturn)
        {
            const BOOL allowed = actionOptions.melee && actionOptions.attackReturn;
            const LPCSTR why = reasonFor(allowed, physical.melee, disabledByScript);
            rows.push_back(ActionRow{eAction::RETURN, allowed, why});
            rows.push_back(ActionRow{eAction::NO_RETURN, allowed, why});
        }
        else if (hasShooting || hasArea || hasSpell)
            rows.push_back(ActionRow{eAction::MELEE, actionOptions.melee, reasonFor(actionOptions.melee, physical.melee, disabledByScript)});
    }
    if (hasShooting)
    {
        LPCSTR why = stack->info.numberShots <= 0 ? Text("reason.no_shots", "No shots left")
                                                  : Text("reason.cannot_shoot", "Enemies too close");
        rows.push_back(ActionRow{eAction::SHOOT, actionOptions.shoot, reasonFor(actionOptions.shoot, physical.shoot, why)});
    }
    if (hasArea)
    {
        LPCSTR why = stack->info.numberShots <= 0 ? Text("reason.no_shots", "No shots left")
                                                  : Text("reason.cannot_shoot", "Enemies too close");
        rows.push_back(ActionRow{eAction::AREA_SHOT, actionOptions.areaShot,
                                 reasonFor(actionOptions.areaShot, physical.areaShot, why)});
    }
    if (hasSpell)
    {
        const BOOL allowed = actionOptions.castEnemy || actionOptions.castAlly || actionOptions.castHex;
        const BOOL physicallyAllowed = physical.castEnemy || physical.castAlly || physical.castHex;
        LPCSTR why = stack->info.spellCharges <= 0 ? Text("reason.no_charges", "No casts left")
                     : raises                      ? Text("reason.no_corpse", "No corpse within reach")
                                                   : Text("reason.no_target", "No target");
        rows.push_back(ActionRow{eAction::CAST, allowed, reasonFor(allowed, physicallyAllowed, why)});
    }
    if (raises)
        rows.push_back(ActionRow{eAction::MOVE, actionOptions.castHex,
                                 reasonFor(actionOptions.castHex, physical.castHex,
                                           stack->info.spellCharges <= 0
                                               ? Text("reason.no_charges", "No casts left")
                                               : Text("reason.no_corpse", "No corpse within reach"))});
    if (hasBreath)
        rows.push_back(ActionRow{eAction::BREATH, actionOptions.breath && actionOptions.melee,
                                 reasonFor(actionOptions.breath && actionOptions.melee, physical.breath, disabledByScript)});

    if (newTurn)
    {
        selectedAction = eAction::NONE;
        if (menuOpen)
            battlefieldNeedsRedraw = TRUE;
        menuOpen = FALSE;
        hoveredRow = -1;
    }
    const ActionRow *row = FindRow(selectedAction);
    if (!row || !row->enabled || selectedAction == eAction::AREA_SHOT)
        selectedAction = eAction::NONE;
    if (rows.size() < 2)
    {
        battlefieldNeedsRedraw |= menuOpen;
        menuOpen = FALSE;
    }
    menuNeedsRender = TRUE;
    buttonNeedsRedraw |= oldRows != rows.size() || oldSelection != selectedAction ||
                         oldButtonVisible != (rows.size() > 1);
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

eAction SwitcherDlgPanel::NextAvailableAction(eAction from) const
{
    if (rows.size() < 2)
        return eAction::NONE;
    size_t start = 0;
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].action == from)
            start = i;
    for (size_t step = 1; step < rows.size(); ++step)
    {
        const ActionRow &row = rows[(start + step) % rows.size()];
        if (row.enabled)
            return row.action;
    }
    return from;
}

void SwitcherDlgPanel::UpdateMenuLayout()
{
    if (!menu.item || !actionSwitchButton)
        return;
    if (menuNeedsRender)
    {
        menuNeedsRender = FALSE;
        LPCSTR title = currentStack && currentStack->info.nameSingular ? currentStack->info.nameSingular : "";
        menu.Render(rows, selectedAction, title, actionSwitchButton->GetDef(), hoveredRow, currentStack);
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
    const BOOL eligible = IsEligibleForCurrentPlayer(manager);
    const BOOL special = eligible && rows.size() > 1;
    if (menu.item)
    {
        if (special && menuOpen)
        {
            UpdateMenuLayout();
            menu.item->Show();
        }
        else
            menu.item->HideDeactivate();
    }
    if (actionSwitchButton)
    {
        const eAction shown = special ? selectedAction : eAction::NONE;
        static char hint[256];
        snprintf(hint, sizeof(hint), Text("button.hint", "Current action: %s. Click: list of actions, ALT: next action."),
                  RowName(shown, currentStack));
        actionSwitchButton->SetHints(hint, ActionText(shown, true), FALSE);
        SetActionFrames(actionSwitchButton, shown);
        if (!eligible)
        {
            actionSwitchButton->Show();
            actionSwitchButton->DeActivate();
            actionSwitchButton->RemoveState(eControlState::PRESSED | eControlState::SELECTED);
            actionSwitchButton->Shade();
        }
        else if (special)
        {
            actionSwitchButton->UnShade();
            actionSwitchButton->ShowActivate();
        }
        else
            actionSwitchButton->HideDeactivate();
    }
}

void SwitcherDlgPanel::PublishStrikeReturn() const
{
    // The mod's ERM damage hint reads i^StrikeReturn^: 20 = return after the attack, 17 = stay.
    if (currentStack && (HasRow(eAction::RETURN) || HasRow(eAction::NO_RETURN)))
        source::SetErmInt("StrikeReturn", selectedAction == eAction::NO_RETURN ? 17 : 20);
}

void SwitcherDlgPanel::OpenMenu(const BOOL open)
{
    const BOOL value = open && rows.size() > 1;
    if (menuOpen == value)
        return;
    menuOpen = value;
    hoveredRow = -1;
    menuNeedsRender = TRUE;
    battlefieldNeedsRedraw = TRUE;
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
        ShowStatus(ActionText(r.action, false));
        return;
    }
    static char text[256];
    snprintf(text, sizeof(text), "%s: %s", RowName(r.action, currentStack), r.reason ? r.reason : "");
    ShowStatus(text);
}

void SwitcherDlgPanel::SelectAction(eAction action, H3CombatManager *manager)
{
    const ActionRow *row = FindRow(action);
    if (!CanInteract(manager) || !row || !row->enabled)
        return;
    if (menuOpen)
    {
        menuOpen = FALSE;
        battlefieldNeedsRedraw = TRUE;
    }
    if (action == eAction::AREA_SHOT)
    {
        OpenAreaPicker(manager);
        return;
    }
    const bool changed = selectedAction != action;
    if (changed)
        aoe::ResetTargeting(manager);
    selectedAction = action;
    breathHintHex = -1;
    PublishStrikeReturn();
    // Recalculate the native cursor at the next mouse message, even on the same hex.
    manager->mouseCoord = -1;
    manager->moveType = -99;
    buttonNeedsRedraw = TRUE;
    menuNeedsRender = TRUE;
    UpdateButtonStates();
    // Regenerate the movement shading (the breath mode stands still), redraw, and enqueue a mouse move
    // to update the cursor and the hint even on the same hex.
    THISCALL_3(INT, 0x4934B0, manager, 0, 1);
    battlefieldNeedsRedraw = TRUE;
    Refresh();
    RefreshInput();
}

void SwitcherDlgPanel::CycleByAlt(H3CombatManager *manager)
{
    // Once per key press; the list stays as it is (closed, or open and redrawn).
    if (altHeld)
        return;
    altHeld = TRUE;
    const BOOL wasOpen = menuOpen;
    SelectAction(NextAvailableAction(selectedAction), manager);
    if (wasOpen && selectedAction != eAction::AREA_SHOT && manager->action == eCombatAction::CANCEL)
        OpenMenu(TRUE);
    Refresh();
}

void SwitcherDlgPanel::OpenAreaPicker(H3CombatManager *manager)
{
    // G, ALT and the list share this single transient target picker. It is selected only while it is open.
    const eAction before = selectedAction == eAction::AREA_SHOT ? eAction::NONE : selectedAction;
    selectedAction = eAction::AREA_SHOT;
    pickerRequest = 0;
    pendingButton = -1;
    UpdateButtonStates();
    buttonNeedsRedraw = TRUE;
    Refresh();
    aoe::OpenForActiveStack();
    if (manager->action == eCombatAction::SHOOT)
        return; // confirmed: the shot is processed next
    const INT request = pickerRequest;
    pickerRequest = 0;
    pendingButton = -1;
    selectedAction = before;
    if (request == 1)
    {
        // ALT in the picker: on to the mode after the area shot. Leave the picker first; never nest dialogs.
        const eAction next = NextAvailableAction(eAction::AREA_SHOT);
        if (next != eAction::AREA_SHOT)
        {
            SelectAction(next, manager);
            return;
        }
    }
    manager->mouseCoord = -1;
    manager->moveType = -99;
    if (request == 2)
        OpenMenu(TRUE);
    UpdateButtonStates();
    buttonNeedsRedraw = TRUE;
    battlefieldNeedsRedraw |= manager->action == eCombatAction::CANCEL;
    Refresh();
    THISCALL_1(void, 0x472730, manager->dlg);
    RefreshInput();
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

BOOL SwitcherDlgPanel::HandleAreaShotSwitch(H3Msg *msg)
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!msg || selectedAction != eAction::AREA_SHOT || !IsEligibleForCurrentPlayer(manager) || rows.size() < 2)
        return FALSE;
    // The target picker deactivates the parent dialog: ALT and a click on the action button are read here.
    // The ALT press that opened the picker (held, repeating) does not count.
    if (altHeld && !AltDown())
        altHeld = FALSE;
    if (msg->IsKeyDown() && msg->GetKey() == eVKey::H3VK_ALT && !altHeld)
    {
        pickerRequest = 1;
        altHeld = TRUE; // this key press is used up
        return TRUE;
    }
    if (msg->command == eMsgCommand::MOUSE_BUTTON || static_cast<INT>(msg->command) == 8)
    {
        INT x = 0, y = 0;
        H3POINT::GetCursorPosition(x, y);
        if (ButtonContains(x, y))
        {
            pickerRequest = 2;
            return TRUE;
        }
    }
    return FALSE;
}

BOOL SwitcherDlgPanel::HandleMenuMessage(H3CombatManager *manager, H3Msg *msg)
{
    INT screenX = 0, screenY = 0;
    H3POINT::GetCursorPosition(screenX, screenY);
    INT x = 0, y = 0;
    const BOOL inside = MenuContains(screenX, screenY, x, y);
    const INT row = inside ? menu.RowAt(x, y) : -1;

    if (msg->IsMouseOver())
    {
        if (row != hoveredRow)
        {
            hoveredRow = row;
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
        if (row >= 0)
        {
            H3Messagebox::RMB(ActionText(rows[row].action, true));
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
                SelectAction(rows[row].action, manager);
            else
                ShowRowHint(row);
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
    INT x = 0, y = 0;
    H3POINT::GetCursorPosition(x, y);
    const INT hex = manager->SquareAtCoordinates(x - manager->dlg->GetX(), y - manager->dlg->GetY());
    const bool onField = hex >= 0 && hex < 187 && hex % 17 != 0 && hex % 17 != 16;
    if (msg->subtype == eMsgSubtype::RBUTTON_DOWN)
    {
        if (!onField)
            return FALSE;
        // As the mod's ERM did: a right-click on the battlefield leaves the breath mode.
        SelectAction(eAction::NONE, manager);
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

void SwitcherDlgPanel::AfterMouseOver(H3CombatManager *manager)
{
    H3CombatCreature *stack = manager->activeStack;
    if (!stack || !manager->dlg)
        return;
    INT x = 0, y = 0;
    H3POINT::GetCursorPosition(x, y);
    const INT hex = manager->SquareAtCoordinates(x - manager->dlg->GetX(), y - manager->dlg->GetY());
    const bool onField = hex >= 0 && hex < 187 && hex % 17 != 0 && hex % 17 != 16;
    if (selectedAction == eAction::BREATH)
    {
        if (!onField)
        {
            breathHintHex = -1;
            return;
        }
        // As the mod's ERM did: its breath cursor (CRCOMBAT.def frame 20) on a target, X elsewhere.
        const bool target = breath::PlanFor(manager, stack, hex).kind != breath::PlanKind::NONE;
        if (hex != breathHintHex)
        {
            breathHintHex = hex;
            breath::ShowHint(manager, stack, hex);
        }
        SetCombatCursor(target ? CURSOR_BREATH : CURSOR_FORBIDDEN);
        return;
    }
    // Raising a broken war machine (Combat_MvStackAbility's resurrection of war machines): a wrench instead of the
    // resurrection cursor. 0x5A3FD0 gives the body the resurrection would raise there (MSA's choice when it is on).
    if (onField && manager->moveType == 20 && source::CanResurrect(stack) && CombatCursorHas(CURSOR_REPAIR))
    {
        H3CombatCreature *body = THISCALL_4(H3CombatCreature *, 0x5A3FD0, manager, stack->side, hex, 1);
        if (body && IsWarMachine(body))
            SetCombatCursor(CURSOR_REPAIR);
    }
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
        instance->pendingButton = msg->itemId;
    return 0;
}

INT __stdcall SwitcherDlgPanel::H3CombatDlg_Procedure(HiHook *h, H3CombatManager *manager, H3Msg *msg)
{
    if (!instance || !manager || !msg || manager->dlg != instance->dialog || !ActionSwitcher::Get().IsEnabled())
        return THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);

    SwitcherDlgPanel &panel = *instance;
    if (altHeld && !AltDown())
        altHeld = FALSE;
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
    const BOOL special = panel.rows.size() > 1;

    if (special && msg->IsKeyDown())
    {
        const INT key = msg->GetKey();
        INT index = -1;
        if (key == eVKey::H3VK_ALT)
        {
            panel.pendingButton = -1; // the button's ALT hotkey: the same key press
            altKeyTick = GetTickCount();
            panel.CycleByAlt(manager);
            return TRUE;
        }
        if (key == eVKey::H3VK_G)
        {
            const ActionRow *area = panel.FindRow(eAction::AREA_SHOT);
            if (area && area->enabled)
            {
                panel.pendingButton = -1;
                panel.SelectAction(eAction::AREA_SHOT, manager);
                return TRUE;
            }
            if (panel.HasRow(eAction::BREATH))
            {
                panel.SelectAction(panel.selectedAction == eAction::BREATH ? eAction::NONE : eAction::BREATH, manager);
                return TRUE;
            }
        }
        if (key == eVKey::H3VK_ESCAPE)
        {
            if (panel.menuOpen)
            {
                panel.OpenMenu(FALSE);
                panel.Refresh();
                return TRUE;
            }
            if (panel.selectedAction == eAction::BREATH)
            {
                panel.SelectAction(eAction::NONE, manager);
                return TRUE;
            }
        }
        if (panel.menuOpen && IsDigitKey(key, index))
        {
            if (index < static_cast<INT>(panel.rows.size()))
            {
                if (panel.rows[index].enabled)
                    panel.SelectAction(panel.rows[index].action, manager);
                else
                    panel.ShowRowHint(index);
            }
            return TRUE;
        }
    }
    if (special && panel.menuOpen && panel.HandleMenuMessage(manager, msg))
        return TRUE;
    if (special && panel.selectedAction == eAction::BREATH && panel.HandleBreathMessage(manager, msg))
        return TRUE;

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
    panel.pendingButton = -1;
    if (buttonId == BUTTON_ID && special)
    {
        if (GetTickCount() - altKeyTick < 500)
        {
            // the ALT hotkey's click for a key press already handled above
        }
        else if (AltDown())
            panel.CycleByAlt(manager); // the ALT hotkey, when the key did not reach this procedure
        else
        {
            panel.OpenMenu(!panel.menuOpen);
            panel.Refresh();
        }
        return TRUE;
    }
    panel.Refresh();
    const INT result = THISCALL_2(INT, h->GetDefaultFunc(), manager, msg);
    // The game has set its cursor and hint for the hex under the mouse; some modes replace them.
    if (special && msg->IsMouseOver() && instance == &panel && panel.CanInteract(manager))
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
        instance->actionsNeedRefresh = TRUE;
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

const StackActionOptions *ActionSwitcher::GetActiveOptions(const H3CombatCreature *stack) const
{
    H3CombatManager *manager = P_CombatManager->Get();
    if (!state || !switcherDlgPanel || !manager || manager->dlg != switcherDlgPanel->dialog ||
        manager->activeStack != stack || switcherDlgPanel->currentStack != stack ||
        switcherDlgPanel->checkingAvailability || switcherDlgPanel->checkingMovement ||
        !switcherDlgPanel->IsEligibleForCurrentPlayer(manager))
        return nullptr;
    return &switcherDlgPanel->actionOptions;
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
    if (actionDepth)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, target);
    const eAction action = instance ? instance->GetActiveAction(stack) : eAction::NONE;
    const StackActionOptions *options = instance ? instance->GetActiveOptions(stack) : nullptr;
    if (options && !(action == eAction::AREA_SHOT ? options->areaShot : options->shoot))
        return FALSE;
    if (action == eAction::MELEE || action == eAction::MOVE || action == eAction::CAST || action == eAction::RETURN ||
        action == eAction::NO_RETURN || action == eAction::BREATH)
        return FALSE;
    return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, target);
}

BOOL8 __stdcall ActionSwitcher::Y_CanCast(HiHook *h, H3CombatCreature *stack, INT hex)
{
    if (actionDepth)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, hex);
    const eAction action = instance ? instance->GetActiveAction(stack) : eAction::NONE;
    if (action != eAction::NONE && action != eAction::CAST)
        return FALSE;
    const StackActionOptions *options = instance ? instance->GetActiveOptions(stack) : nullptr;
    if (options && hex >= 0 && hex < 187)
    {
        H3CombatCreature *target = P_CombatManager->squares[hex].GetCreature();
        const BOOL allowed = !target || target->numberAlive <= 0                ? options->castHex
                             : target->GetSide() == stack->GetSide() ? options->castAlly
                                                                     : options->castEnemy;
        if (!allowed)
            return FALSE;
    }
    return THISCALL_2(BOOL8, h->GetDefaultFunc(), stack, hex);
}

INT __stdcall ActionSwitcher::Y_GetCursorAction(HiHook *h, H3CombatManager *manager, INT hex)
{
    const int cursor = THISCALL_2(INT, h->GetDefaultFunc(), manager, hex);
    const eAction action = instance ? instance->GetActiveAction(manager->activeStack) : eAction::NONE;
    // Breath mode keeps the game's cursor type (the stack stands still, so it is an attack next to it or nothing):
    // the picture and the hint are set after the game's mouse handling (AfterMouseOver), clicks never reach it.
    const StackActionOptions *options = instance ? instance->GetActiveOptions(manager->activeStack) : nullptr;
    if (options && cursor == 7 && !options->melee)
        return 0;
    // Native cursor values: 1 walk, 2 fly, 3/15 shoot, 7 melee, 20 creature spell.
    // Preserve native reachability, direction, target and command parameters.
    const bool movement = cursor == 1 || cursor == 2 || cursor == 22;
    if (action == eAction::MOVE && !movement)
        return 0;
    // Shooting mode keeps the stock shooter behaviour: shoot at enemies and walk to empty hexes.
    if (action == eAction::SHOOT && cursor != 3 && cursor != 15 && !movement)
        return 0;
    if (action == eAction::CAST && cursor != 20)
    {
        // Casting on living creatures does not compete with walking on an empty
        // hex. Keep the explicit CAST/MOVE choice only for reachable corpse casts.
        if (!movement || instance->switcherDlgPanel->actionOptions.castHex)
            return 0;
    }
    return cursor;
}

INT __stdcall ActionSwitcher::Y_GetStackSpeed(HiHook *h, H3CombatCreature *stack)
{
    // The breath mode stands still: no movement range, no walking (formerly !!BM:S0 in ERM).
    if (instance && instance->state && instance->switcherDlgPanel && instance->switcherDlgPanel->IsBreathModeFor(stack))
        return 0;
    return THISCALL_1(INT, h->GetDefaultFunc(), stack);
}

void __stdcall ActionSwitcher::Y_MouseHint(HiHook *h, H3CombatManager *manager, INT cursor)
{
    // 0x4923C0 (combat, cursor type) builds the status-bar text for the hex under the mouse (manager->mouseCoord).
    // The game calls it only when the cursor type changes; the breath mode needs its text on every hex.
    if (!actionDepth && instance && instance->state && instance->switcherDlgPanel && manager &&
        instance->switcherDlgPanel->IsBreathModeFor(manager->activeStack))
        return; // AfterMouseOver writes the breath hint for every hex
    THISCALL_2(void, h->GetDefaultFunc(), manager, cursor);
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
    _PI->WriteHiHook(0x4923C0, THISCALL_, Y_MouseHint);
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
