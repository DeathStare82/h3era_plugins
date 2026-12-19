#pragma once
// Combat_MVStackActions: the action button of the battle's bottom bar and the list of action modes it opens.
//  - The button shows the stack's CURRENT action mode. A turn starts from the stack's base action: shoot for a
//    shooter with shots, return for strike-and-return units, move for units that cannot attack, melee otherwise.
//  - Clicking the button opens the list (no "default action" row any more); ALT moves to the next usable mode
//    in list order without opening it. A stack with a single mode gets a fixed, greyed button.
//  - Modes: melee, shoot, area shot (aoe_attack.cpp, a normal mode now: no target picker), creature spell /
//    resurrection, move, attack and return / stay, in-place breath (Breath.cpp), Magical's magic arrow and rows
//    that ERM scripts add (ErmApi.cpp).
//  - A mode lasts one turn: every new turn of a stack starts from its base action.

#include "pch.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace switcher
{
namespace aoe
{
enum class AreaShotType : INT { NONE = 0, FIRE = 1, DEATH = 2, PHYSICAL = 3 };
AreaShotType GetAreaShotType(const H3CombatCreature *stack);
bool CanDealAreaDamage(const H3CombatCreature *target, AreaShotType type);
void InstallTypes(PatcherInstance *patcher);
bool HasAbility(const H3CombatCreature *stack); // the unit can fire area shots at all (shots left or not)
bool IsAvailable(const H3CombatCreature *stack); // ... and can shoot now
// The area shot mode: the battlefield shows the hit area under the mouse, a click shoots there.
void Hover(H3CombatManager *manager, INT hex, bool force); // mouse on a battlefield hex (force: write the text again)
void Leave(H3CombatManager *manager);           // mouse left the battlefield: highlights off
bool Fire(H3CombatManager *manager, INT hex);   // sets the shot; false = not a target there
void ResetTargeting(H3CombatManager *manager);
bool SplashHooked(); // the explosion's placement on the aimed hex is in the game (see aoe_attack.cpp)
void Install(PatcherInstance *patcher);
void SetEnabled(bool enabled);
} // namespace aoe

// Action numbers, as ERM sees them (MVA_GetStackAction etc.). Built-in icons of icmaltq.def have the same numbers
// (icon n = frames n*3 normal, n*3+1 pressed, n*3+2 disabled).
enum class eAction : INT
{
    NONE = 0,
    MELEE,
    SHOOT,
    CAST,
    MOVE,
    RETURN,
    NO_RETURN,
    AREA_SHOT,
    BREATH,
    MAGIC_ARROW, // Magical (the mod's spell 32, marked on stacks by spell 37)
    CUSTOM,      // a row added by ERM (MVA_AddUnitAction / MVA_AddStackAction); its id tells which
    CATAPULT,    // the catapult's turn (Ballistics)
    FIRST_AID,   // the first aid tent's turn (First Aid)
    COUNT
};

constexpr INT ICON_CUSTOM_DEFAULT = static_cast<INT>(eAction::CUSTOM);

// Other plugins and ERM scripts that the action rows depend on. Every one of them is optional: what is missing
// only turns its part off.
namespace source
{
// Combat_MvStackAbility (MSA_QueryStack export). Kind: 0 the game decides, 1 casts like Faerie Dragons,
// 2 resurrects like Archangels, -1 its ability was taken away, -2 MSA is not there.
INT StackKind(const H3CombatCreature *stack);
// Area shot set by MSA for this stack: -1 not set there (or no MSA), 0 one target, 1 fire, 2 death cloud, 3 physical.
INT AreaShotSetting(const H3CombatCreature *stack);
bool HasStrikeAndReturn(const H3CombatCreature *stack); // the game's / Typhon's harpy ability or the mod's ERM list
bool CanResurrect(const H3CombatCreature *stack);
// Hit points a resurrecting stack brings back per creature: Combat_MvStackAbility's setting (MSA_QueryStack 3, or
// !!FU(MSA_GetStackResurrector) x4), else the Archangels' 100.
INT ResurrectHitPoints(const H3CombatCreature *stack);       // resurrection is this unit's creature spell
// What kind of creature spell the stack has. Only spells on enemies get their own row ("creature spell");
// spells on allies and resurrection are cast in the ordinary modes (the spell cursor over an ally / a corpse).
constexpr INT CAST_NONE = 0;     // no creature spell
constexpr INT CAST_ENEMY = 1;    // cast on enemies (Faerie Dragon...): its own "creature spell" row
constexpr INT CAST_FRIENDLY = 2; // cast on allies / their corpses (Archangel...): no row, cast in the ordinary modes
constexpr INT CAST_ASK = -1;     // the game says where (Typhon, Combat_MvStackAbility): a row once an enemy is a target
INT CastSource(const H3CombatCreature *stack);
INT ErmFunctionId(LPCSTR name);                         // 0 = no ERM script defines !?FU(name)
void SetErmInt(LPCSTR name, INT value);                 // SN:W^name^ / i^name^
// Calls !?FU(id) with x1..x(count) = args; results = x1..x16 after it. false: no such function or no ERA.
bool CallErm(INT functionId, const INT *args, INT count, INT *results);
// ERM string argument of a plugin function: ^text^, z1..z1000, z-1..z-10 or an ERA temporary string. "" if none.
// ERT strings (z202291 ...): when the game's table does not have them, from the mod's .ert files, then through ERA.
std::string ErmString(INT index);
std::string ErtText(INT index); // an .ert string by number (202291 = z202291), "" if there is none
// Lang json "debug": "1" writes what the plugin decides to MvStackActions.log in the game folder (for bug reports).
void DebugLog(const char *format, ...);
bool DebugEnabled(); // json "debug" is "1"
} // namespace source

// Frames of the battle cursors (CRCOMBAT.def, cursor type 2) this plugin uses. The Multiverse mod's CRCOMBAT.def has
// them; a frame the loaded DEF does not have is never set (the game's own cursor stays).
constexpr INT CURSOR_FORBIDDEN = 0;
constexpr INT CURSOR_SHOOT = 3;
constexpr INT CURSOR_SHOOT_HALF = 15; // broken arrow: half damage (range or walls)
constexpr INT CURSOR_BREATH = 20;     // in-place breath target
constexpr INT CURSOR_REPAIR = 21;     // a wrench: raising a broken war machine
bool CombatCursorHas(INT frame);
void SetCombatCursor(INT frame); // only when CRCOMBAT.def has the frame

// Text from Lang\mv_stack_actions.json (key without the "mv_stack_actions." prefix), else the English fallback.
LPCSTR Text(LPCSTR key, LPCSTR fallback);
INT JsonInt(LPCSTR key, INT fallback); // the same, as a number ("37" -> 37)

// The player's choice in the list: the button shows the current action (default) or the next one (as WoG's did).
// Kept in Runtime\mv_stack_actions.ini, so it lasts for every battle and game.
namespace option
{
bool ButtonShowsNext();
void SetButtonShowsNext(bool next);
} // namespace option
// ERT-style text with %Y<n> / %Z<n> / %z<n> / %X<n> tokens, as the mod's .ert files have it.
struct ErtValues
{
    std::vector<std::pair<std::string, std::string>> items; // token (without %) -> value
    void Set(LPCSTR token, INT value);
    void Set(LPCSTR token, LPCSTR value);
};
std::string FormatErt(LPCSTR text, const ErtValues &values);

// Why the mode changed: x4 of !?FU(MVA_OnActionChanged).
namespace changecause
{
constexpr INT TURN_START = 0; // a new turn starts from the default action
constexpr INT PLAYER = 1;     // the player: the list, a number key, ALT, G, F, ESC
constexpr INT ERM = 2;        // an ERM script: MVA_SelectStackAction / MVA_ResetStackAction
constexpr INT AUTO = 3;       // the plugin: the chosen mode cannot be used any more (after a hero spell...)
} // namespace changecause

// Behaviour of a mode on the battlefield (magic arrow and ERM rows). The same numbers as the ERM functions take.
namespace modeflag
{
constexpr INT STAND_STILL = 1; // no movement range: the stack does not walk
constexpr INT NO_MELEE = 2;    // no sword cursor (no melee attack)
constexpr INT NO_SHOOT = 4;    // no arrow cursor (no ordinary shot)
constexpr INT NO_SPELL = 8;    // no creature spell
constexpr INT KEEP_HINT = 16;  // the mode's hint stays on the status bar while the mouse is on the battlefield
constexpr INT AIM_ENEMY = 32;  // arrow cursor on enemy stacks, X elsewhere
constexpr INT ALL = 63;
} // namespace modeflag

// Rows and settings that ERM scripts give (ErmApi.cpp).
namespace custom
{
struct RowDef
{
    INT id = 0;
    INT icon = ICON_CUSTOM_DEFAULT;
    INT flags = 0;
    std::string name, sub, hint, rmc;
};
std::vector<RowDef> RowsFor(const H3CombatCreature *stack); // its unit's rows, then the stack's own
bool RowFor(const H3CombatCreature *stack, INT id, RowDef &row);
bool RowEnabled(const H3CombatCreature *stack, INT id, std::string &reason);
bool NoAttack(const H3CombatCreature *stack); // MVA_SetUnitNoAttack / MVA_SetStackNoAttack
void Register();                              // the ERM functions and the battle / game resets
} // namespace custom

// Magical: the magic arrow row (Lang json "magical").
namespace magical
{
struct State
{
    bool present = false; // the stack is under Magical (its marker spell has a duration)
    INT duration = 0;     // turns left
    INT level = 0;        // spell level the cost is taken for
    INT cost = 0;         // turns one magic arrow uses
};
State For(const H3CombatCreature *stack);
INT Flags(); // battlefield behaviour of the mode (modeflag bits)
} // namespace magical

namespace breath
{
enum class PlanKind : INT
{
    NONE = 0,   // not a target: X cursor, "choose a stack" hint
    ADJACENT,   // the game's own attack on a stack next to the attacker
    THROUGH,    // the game's own attack on the stack in between; the breath goes on to the stack behind it
    STRIKE      // two hexes away, nothing in between: a strike without retaliation on that stack only
};

struct Plan
{
    PlanKind kind = PlanKind::NONE;
    H3CombatCreature *target = nullptr; // the stack under the cursor
    H3CombatCreature *first = nullptr;  // the stack the game attacks (ADJACENT: target, THROUGH: the one in between)
    H3CombatCreature *behind = nullptr; // the stack the breath reaches behind "first" (ADJACENT / THROUGH)
    INT firstHex = -1;                  // hex of "first" next to the attacker
    INT hex = -1;                       // hovered hex
};

bool HasAbility(const H3CombatCreature *stack); // two-hex (breath) attack, not a war machine
bool DistantAllowed();                          // strikes two hexes away (not in network battles)
Plan PlanFor(H3CombatManager *manager, H3CombatCreature *attacker, INT hex);
bool AnyTarget(H3CombatManager *manager, H3CombatCreature *attacker); // any stack the mode can attack now
void ShowHint(H3CombatManager *manager, H3CombatCreature *attacker, INT hex);
// Sets the battle action for a click on the hex. false: not a target, nothing set.
bool IssueAction(H3CombatManager *manager, H3CombatCreature *attacker, INT hex);
void BeforeAction(H3CombatManager *manager); // ProcessAction: the strike, temporary flags
void AfterAction(H3CombatManager *manager);
void Reset();
} // namespace breath

class ActionSwitcher;

// What the stack can do. Rows are built from the "physical" flags (the game's rules), greyed out by the ERM
// determination callback (SetOnBattleStackActionDetermination).
struct StackActionOptions
{
    BOOL melee = FALSE;
    BOOL shoot = FALSE;
    BOOL areaShot = FALSE;
    BOOL castEnemy = FALSE;
    BOOL castAlly = FALSE;
    BOOL castHex = FALSE;
    BOOL attackReturn = FALSE;
    BOOL breath = FALSE;
};

// One line of the list.
struct ActionRow
{
    eAction action = eAction::NONE;
    BOOL enabled = TRUE;
    std::string reason; // why it is greyed out
    INT customId = 0;   // eAction::CUSTOM: the id ERM gave it
    INT icon = -1;      // icon of icmaltq.def, -1 = the action's own
    INT flags = 0;      // eAction::CUSTOM: modeflag bits
    std::string name, sub, hint, rmc; // eAction::CUSTOM: texts from ERM
    INT Icon() const { return icon >= 0 ? icon : static_cast<INT>(action); }
    bool Is(eAction a, INT id) const { return action == a && (a != eAction::CUSTOM || customId == id); }
};

LPCSTR RowName(const ActionRow &row, const H3CombatCreature *stack);
LPCSTR RowSub(const ActionRow &row, const H3CombatCreature *stack);
LPCSTR ActionKey(eAction action); // json key part: "none", "melee", ...

class ActionMenu
{
  public:
    static constexpr INT FRAME = 16;  // frame width of the list picture (MvActLst)
    static constexpr INT SEGMENT = 32; // frame segment length: panel sizes are whole segments
    static constexpr INT TILE = 128;   // period of the centre texture
    static constexpr INT WIDTH = 2 * FRAME + 8 * SEGMENT; // at least; a title that needs more gets more segments
    static constexpr INT MAX_WIDTH = WIDTH + 5 * SEGMENT;
    static constexpr INT ROW_HEIGHT = 40;
    static constexpr INT HEADER = 18;
    static constexpr INT FOOTER = 36; // key help line + the button picture option (radio buttons)

    H3DlgPcx16 *item = nullptr;
    INT width = WIDTH;
    INT height = 0;
    INT contentTop = 0; // first row, in panel coordinates

    ~ActionMenu();
    INT OptionAt(INT x, INT y) const; // panel coordinates -> 0 "current action", 1 "next action", -1 = none
    void Render(const std::vector<ActionRow> &rows, const ActionRow *current, LPCSTR title, H3LoadedDef *icons,
                INT hovered, const H3CombatCreature *stack, bool showNext, INT hoveredOption);
    INT RowAt(INT x, INT y) const; // panel coordinates -> row index, -1 = none
    static INT HeightFor(size_t rows);

  private:
    H3LoadedPcx *art = nullptr;
    BOOL artTried = FALSE;
    H3Font *nameFont = nullptr;
    H3Font *smallFont = nullptr;
    size_t rowCount = 0;
    INT optionTop = -1;   // the radio buttons' line, panel coordinates
    INT optionX[3] = {};  // left of option 0, option 1, right end
    void DrawBackground(H3LoadedPcx16 *canvas, INT width, INT height);
};

// Frame index of an icon in the button DEF, falling back to the generic icons when the DEF has no such frames.
INT IconFrame(H3LoadedDef *def, INT icon, INT state);

class SwitcherDlgPanel
{
    friend class ActionSwitcher;

  public:
    static constexpr int BUTTON_ID = 2030;
    static constexpr int MENU_ID = 2031;
    static SwitcherDlgPanel *instance;

  private:
    H3CombatBottomPanel *bottomPanel = nullptr;
    H3CombatDlg *dialog = nullptr;
    H3DlgCustomButton *actionSwitchButton = nullptr;
    ActionMenu menu;
    std::vector<ActionRow> rows;
    StackActionOptions actionOptions; // what the stack can do now (after ERM)
    StackActionOptions scriptBlocked; // what the ERM determination callback took away from what the game allows
    H3CombatCreature *currentStack = nullptr;
    INT currentTurn = -1;
    eAction selectedAction = eAction::NONE;
    INT selectedCustom = 0;
    BOOL noAttack = FALSE; // the current stack cannot attack (MVA_SetUnitNoAttack / MVA_SetStackNoAttack)
    BOOL raises = FALSE;   // the current stack raises the dead (Archangel...): corpses are friendly spell targets
    INT blockedAttackHex = -1; // hex where an attack cursor was taken away from a unit that cannot attack
    INT noAttackHintHex = -1; // hex whose "cannot attack" text is on the status bar
    INT raiseHintHex = -1;    // hex whose resurrection text is on the status bar
    INT debugHex = -1;        // hex last written to the debug log
    BOOL hintRebuilt = FALSE; // the game wrote its mouse text again (and !?MM0 ran): the mode's own text goes back
    BOOL menuOpen = FALSE;
    BOOL checkingAvailability = FALSE;
    BOOL checkingMovement = FALSE;
    BOOL actionsNeedRefresh = TRUE;
    BOOL buttonNeedsRedraw = FALSE;
    BOOL battlefieldNeedsRedraw = FALSE;
    BOOL menuNeedsRender = TRUE;
    INT pendingButton = -1;
    BOOL pendingFromAlt = FALSE;  // the button's callback saw ALT in its message
    INT magicFlags = 0;           // modeflag bits of the magic arrow (Lang json magical.flags)
    INT hoveredRow = -1;
    INT hoveredOption = -1; // radio button under the mouse in the list
    INT breathHintHex = -1; // hex the breath hint was last written for
    INT modeHintHex = -1;   // hex the magic arrow / ERM mode hint was last written for
    BOOL passTurnPending = FALSE;      // MVA_OnActionClick ended the turn: the stack stands still for that action
    BOOL actionChangedPending = FALSE; // MVA_OnActionChanged still to be called
    INT changeCause = changecause::TURN_START; // x4 of that call
    eAction reportedAction = eAction::NONE; // what ERM was last told this turn (x5/x6 of the next call)
    INT reportedCustom = 0;
    BOOL castDefault = FALSE;       // the stack's creature spell is its default action while it can be cast
    BOOL shadingNeedsRegen = FALSE; // a stand-still mode started without SelectAction: movement range to redo
    BOOL lastStandStill = FALSE;
    bool castEnemySeen[42] = {}; // stacks whose creature spell could hit an enemy this battle: they keep the row

  public:
    explicit SwitcherDlgPanel(H3CombatBottomPanel *combatBottomPanel);
    ~SwitcherDlgPanel();

    eAction GetSelectedAction() const
    {
        return checkingMovement ? eAction::MOVE : checkingAvailability ? eAction::NONE : selectedAction;
    }
    INT GetSelectedCustom() const { return selectedAction == eAction::CUSTOM ? selectedCustom : 0; }
    INT ModeFlags() const; // modeflag bits of the selected mode
    BOOL IsStandStillFor(const H3CombatCreature *stack) const;
    BOOL IsBreathModeFor(const H3CombatCreature *stack) const;
    BOOL IsActiveFor(const H3CombatCreature *stack) const; // the stack is the current human stack, settled
    // ERM: select a mode for the active stack (MVA_SelectStackAction; NONE = its default action).
    BOOL SelectFromErm(const H3CombatCreature *stack, eAction action, INT customId);
    // ERM: the default action of the stack whose turn it is (MVA_GetStackDefaultAction).
    void DefaultOf(const H3CombatCreature *stack, eAction &action, INT &customId) const;
    // ERM: the mode of the stack whose turn it is (also during its action), NONE for any other stack.
    void ModeOf(const H3CombatCreature *stack, eAction &action, INT &customId) const;
    void RequestRefresh() { actionsNeedRefresh = TRUE; }

  private:
    void Draw();
    void Refresh();
    void InitNewStackAttackType();
    BOOL CanMoveToHex(H3CombatManager *manager, H3CombatCreature *stack, INT hex);
    const ActionRow *FindRow(eAction action, INT customId = 0) const;
    const ActionRow *SelectedRow() const { return FindRow(selectedAction, selectedCustom); }
    const ActionRow *BaseRow() const; // the row a turn starts from
    const ActionRow *NextAvailableRow() const;
    BOOL IsEligibleForCurrentPlayer(H3CombatManager *manager) const;
    BOOL CanInteract(H3CombatManager *manager) const;
    BOOL Switchable() const { return rows.size() > 1; }
    void UpdateButtonStates();
    void UpdateMenuLayout();
    void OpenMenu(BOOL open);
    void SelectAction(eAction action, INT customId, H3CombatManager *manager, INT cause = changecause::PLAYER);
    void SelectBase(H3CombatManager *manager, INT cause = changecause::PLAYER);
    void CycleByAlt(H3CombatManager *manager);
    void ShowRowHint(INT row);
    void ShowStatus(LPCSTR text);
    void ShowFixedMessage();
    void PublishStrikeReturn() const;
    void FireActionChanged(INT cause); // queue MVA_OnActionChanged and call it (now, or after the running one)
    void FlushActionChanged();
    void RegenerateShading(H3CombatManager *manager);
    BOOL MenuContains(INT screenX, INT screenY, INT &x, INT &y) const;
    BOOL ButtonContains(INT screenX, INT screenY) const;
    BOOL HandleMenuMessage(H3CombatManager *manager, H3Msg *msg);
    BOOL HandleBreathMessage(H3CombatManager *manager, H3Msg *msg);
    BOOL HandleAreaMessage(H3CombatManager *manager, H3Msg *msg);
    BOOL HandleErmModeMessage(H3CombatManager *manager, H3Msg *msg);
    void AfterMouseOver(H3CombatManager *manager);
    void ShowModeHint(H3CombatManager *manager, H3CombatCreature *stack, INT hex, H3CombatCreature *target);
    void ShowRaiseHint(H3CombatManager *manager, H3CombatCreature *stack, H3CombatCreature *body);

    static INT __fastcall SwitchPanelButtonProcedure(H3Msg *msg);
    static void __stdcall H3CombatDlg_DrawBattlefield(HiHook *h, H3CombatDlg *dlg, BOOL redraw);
    static INT __stdcall H3CombatDlg_Procedure(HiHook *h, H3CombatManager *manager, H3Msg *msg);
    static INT __stdcall H3CombatManager_ProcessAction(HiHook *h, H3CombatManager *manager, H3Msg *msg, INT argument);
    static _LHF_(H3CombatManager_GetControl);
};

class ActionSwitcher : public IGamePatch
{
    static ActionSwitcher *instance;

  private:
    BOOL state = true;
    SwitcherDlgPanel *switcherDlgPanel = nullptr;
    std::vector<Patch *> interfaceChangePatches;
    HiHook *canShootHook = nullptr;
    HiHook *speedHook = nullptr;
    INT actionDeterminationCallback = 0;

    ActionSwitcher();
    void CreatePatches() noexcept final;

    static _LHF_(Y_BattleMgr_WOG_HarpyReturn);
    static _LHF_(Y_ExecuteMeleeCommand);
    static BOOL8 __stdcall Y_CanShoot(HiHook *h, H3CombatCreature *stack, INT target);
    static BOOL8 __stdcall Y_CanCast(HiHook *h, H3CombatCreature *stack, INT hex);
    static INT __stdcall Y_GetCursorAction(HiHook *h, H3CombatManager *manager, INT hex);
    static INT __stdcall Y_GetStackSpeed(HiHook *h, H3CombatCreature *stack);
    // The game's status-bar text for the hex under the mouse (WoG's !?MM0 runs inside): always the game's; the
    // modes with their own text write it again afterwards.
    static void __stdcall Y_MouseHint(HiHook *h, H3CombatManager *manager, INT cursor);
    static H3CombatBottomPanel *__stdcall Y_CreateBottomPanel(HiHook *h, H3CombatBottomPanel *panel, H3CombatDlg *dlg,
                                                             INT argument);
    static void __stdcall Y_DestroyBottomPanel(HiHook *h, H3CombatBottomPanel *panel);
    // The panel when the stack is the current human stack (settled, not while the plugin asks the game itself).
    const SwitcherDlgPanel *ActivePanel(const H3CombatCreature *stack) const;

  public:
    eAction GetActiveAction(const H3CombatCreature *stack) const;
    INT GetActiveCustom(const H3CombatCreature *stack) const;
    BOOL SetPluginState(bool state) noexcept;
    BOOL IsEnabled() const { return state; }
    static BOOL CanShootNormally(const H3CombatCreature *stack);
    INT NativeSpeed(const H3CombatCreature *stack) const;
    BOOL SetActionDeterminationCallback(INT functionId);
    void DetermineStackActions(H3CombatCreature *stack, StackActionOptions &options);
    SwitcherDlgPanel *Panel() const { return switcherDlgPanel; }
    static ActionSwitcher &Get();
};
} // namespace switcher
