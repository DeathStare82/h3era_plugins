#pragma once
// Combat_MVStackActions: the action button of the battle's bottom bar and the list of action modes it opens.
//  - The button shows the stack's CURRENT action mode; clicking it opens the list, ALT moves to the next usable mode.
//  - Every special unit's list starts with "default action" (the game decides, the circular arrows icon).
//  - Modes: melee, shoot, area shot (aoe_attack.cpp), creature spell / resurrection, move over a corpse,
//    attack and return / stay, and the in-place breath attack (Breath.cpp).
//  - A mode lasts one turn: every new turn of a stack starts from the default action.

#include "pch.h"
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
void OpenForActiveStack();
void ResetTargeting(H3CombatManager *manager);
void Install(PatcherInstance *patcher);
void SetEnabled(bool enabled);
} // namespace aoe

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
    COUNT
};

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
bool CanResurrect(const H3CombatCreature *stack);       // resurrection is this unit's creature spell
bool HasCreatureSpell(const H3CombatCreature *stack);   // any creature spell (resurrection included)
INT ErmFunctionId(LPCSTR name);                         // 0 = no ERM script defines !?FU(name)
void SetErmInt(LPCSTR name, INT value);                 // SN:W^name^ / i^name^
} // namespace source

// Frames of the battle cursors (CRCOMBAT.def, cursor type 2) this plugin uses. The Multiverse mod's CRCOMBAT.def has
// them; a frame the loaded DEF does not have is never set (the game's own cursor stays).
constexpr INT CURSOR_FORBIDDEN = 0;
constexpr INT CURSOR_BREATH = 20;    // in-place breath target
constexpr INT CURSOR_REPAIR = 21;    // a wrench: raising a broken war machine
constexpr INT CURSOR_AREA_SHOT = 24; // area shot aim (as in HotA)
bool CombatCursorHas(INT frame);
void SetCombatCursor(INT frame); // only when CRCOMBAT.def has the frame

// Text from Lang\mv_stack_actions.json (key without the "mv_stack_actions." prefix), else the English fallback.
LPCSTR Text(LPCSTR key, LPCSTR fallback);
// ERT-style text with %Y<n> / %Z<n> / %z<n> / %X<n> tokens, as the mod's .ert files have it.
struct ErtValues
{
    std::vector<std::pair<std::string, std::string>> items; // token (without %) -> value
    void Set(LPCSTR token, INT value);
    void Set(LPCSTR token, LPCSTR value);
};
std::string FormatErt(LPCSTR text, const ErtValues &values);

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
    LPCSTR reason = nullptr; // why it is greyed out
};

LPCSTR RowName(eAction action, const H3CombatCreature *stack);
LPCSTR RowSub(eAction action, const H3CombatCreature *stack);
LPCSTR ActionKey(eAction action); // json key part: "none", "melee", ...

class ActionMenu
{
  public:
    static constexpr INT FRAME = 16;  // frame width of the list picture (MvActLst)
    static constexpr INT SEGMENT = 32; // frame segment length: panel sizes are whole segments
    static constexpr INT TILE = 128;   // period of the centre texture
    static constexpr INT WIDTH = 2 * FRAME + 8 * SEGMENT;
    static constexpr INT ROW_HEIGHT = 40;
    static constexpr INT HEADER = 18;
    static constexpr INT FOOTER = 16;

    H3DlgPcx16 *item = nullptr;
    INT height = 0;
    INT contentTop = 0; // first row, in panel coordinates

    ~ActionMenu();
    void Render(const std::vector<ActionRow> &rows, eAction current, LPCSTR title, H3LoadedDef *icons, INT hovered,
                const H3CombatCreature *stack);
    INT RowAt(INT x, INT y) const; // panel coordinates -> row index, -1 = none
    static INT HeightFor(size_t rows);

  private:
    H3LoadedPcx *art = nullptr;
    BOOL artTried = FALSE;
    H3Font *nameFont = nullptr;
    H3Font *smallFont = nullptr;
    size_t rowCount = 0;
    void DrawBackground(H3LoadedPcx16 *canvas, INT width, INT height);
};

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
    StackActionOptions actionOptions;
    H3CombatCreature *currentStack = nullptr;
    INT currentTurn = -1;
    eAction selectedAction = eAction::NONE;
    eAction actionBeforeAreaShot = eAction::NONE;
    BOOL menuOpen = FALSE;
    BOOL checkingAvailability = FALSE;
    BOOL checkingMovement = FALSE;
    BOOL actionsNeedRefresh = TRUE;
    BOOL buttonNeedsRedraw = FALSE;
    BOOL battlefieldNeedsRedraw = FALSE;
    BOOL menuNeedsRender = TRUE;
    INT pendingButton = -1;
    INT pickerRequest = 0; // set while the area picker is open: 1 = ALT (next mode), 2 = the button (open the list)
    INT hoveredRow = -1;
    INT breathHintHex = -1; // hex the breath hint was last written for

  public:
    explicit SwitcherDlgPanel(H3CombatBottomPanel *combatBottomPanel);
    ~SwitcherDlgPanel();

    BOOL HandleAreaShotSwitch(H3Msg *msg);
    eAction GetSelectedAction() const
    {
        return checkingMovement ? eAction::MOVE : checkingAvailability ? eAction::NONE : selectedAction;
    }
    BOOL IsBreathModeFor(const H3CombatCreature *stack) const;

  private:
    void Draw();
    void Refresh();
    void InitNewStackAttackType();
    BOOL CanMoveToHex(H3CombatManager *manager, H3CombatCreature *stack, INT hex);
    BOOL HasRow(eAction action) const;
    const ActionRow *FindRow(eAction action) const;
    eAction NextAvailableAction(eAction from) const;
    BOOL IsEligibleForCurrentPlayer(H3CombatManager *manager) const;
    BOOL CanInteract(H3CombatManager *manager) const;
    void UpdateButtonStates();
    void UpdateMenuLayout();
    void OpenMenu(BOOL open);
    void SelectAction(eAction action, H3CombatManager *manager);
    void OpenAreaPicker(H3CombatManager *manager);
    void CycleByAlt(H3CombatManager *manager);
    void ShowRowHint(INT row);
    void ShowStatus(LPCSTR text);
    void PublishStrikeReturn() const;
    BOOL MenuContains(INT screenX, INT screenY, INT &x, INT &y) const;
    BOOL ButtonContains(INT screenX, INT screenY) const;
    BOOL HandleMenuMessage(H3CombatManager *manager, H3Msg *msg);
    BOOL HandleBreathMessage(H3CombatManager *manager, H3Msg *msg);
    void AfterMouseOver(H3CombatManager *manager);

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
    static void __stdcall Y_MouseHint(HiHook *h, H3CombatManager *manager, INT cursor);
    static H3CombatBottomPanel *__stdcall Y_CreateBottomPanel(HiHook *h, H3CombatBottomPanel *panel, H3CombatDlg *dlg,
                                                             INT argument);
    static void __stdcall Y_DestroyBottomPanel(HiHook *h, H3CombatBottomPanel *panel);
    const StackActionOptions *GetActiveOptions(const H3CombatCreature *stack) const;

  public:
    eAction GetActiveAction(const H3CombatCreature *stack) const;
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
