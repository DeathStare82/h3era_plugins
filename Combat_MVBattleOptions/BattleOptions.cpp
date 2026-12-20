#include "BattleOptions.h"
#include "OptText.h"

#include <cstring>

// Every address was read in the code of the game file that ERA builds h3era.exe from.
namespace
{
using namespace h3;

// ---------------------------------------------------------------------------------------------- the game's addresses
constexpr DWORD OPTIONS_DO_MODAL = 0x46F2D0;    // TCombatOptionsWindow::doModal, called at 0x4682C0
constexpr DWORD BATTLE_LOOP = 0x473A00;         // combatManager::main, called again and again during a battle
constexpr DWORD PLAYER_MESSAGE = 0x4746B0;      // combatManager::processCombatMsg: the keys and clicks of a player's turn
constexpr DWORD PLAYER_MESSAGE_CALL = 0x473F55; // where the battle loop calls it: "Q" of the installed plugins is here
constexpr DWORD RESULTS_PROC = 0x4716E0;        // the results window's click function
constexpr DWORD MESSAGE_BOX = 0x4F6C00;

constexpr DWORD QUICK_COMBAT = 0x6987CC;    // config: quick combat
constexpr DWORD UNIT_INFO_LEVEL = 0x698818; // config: 0 none, 1 all statistics, 2 spells only
constexpr DWORD NETWORK_GAME = 0x69959C;

// ------------------------------------------------------------------------------------------- items of the game window
constexpr int ID_DEFAULT = 201;
constexpr int ID_AUTO_CREATURES = 225; // first row of the auto combat block
constexpr int ID_INFO_ALL = 233;       // "all statistics"
constexpr int ID_INFO_SPELLS = 234;    // "spells only"
constexpr int ID_CLOSE = 30722;
constexpr int ID_REPLAY = 30723; // the "fight again" button that the battle replay plugin puts on the results window

constexpr int ID_QUICK = 31051;
constexpr int ID_RESTART = 31052;
constexpr int ID_HEALTH = 31053;

constexpr DWORD BUTTON_VTABLE = 0x63BB54;
constexpr DWORD CUSTOM_BUTTON_VTABLE = 0x63BBBC;
constexpr LPCSTR HEALTH_BUTTON_DEF = "HpSttngs.def";
constexpr LPCSTR QUICK_DEF = "MvBtlQck.def";
constexpr LPCSTR RESTART_DEF = "MvBtlRst.def";
constexpr LPCSTR CHECKBOX_DEF = "sysopchk.def";

// Names of the instances that other plugins create.
constexpr LPCSTR REPLAY_INSTANCE = "igrik.BattleReplay";
constexpr LPCSTR HEALTH_INSTANCE = "EraPlugin.CombatHints.daemon_n";
constexpr LPCSTR NEW_OPTIONS_INSTANCE = "EraPlugin.ERA_SystemOptionsExtension.daemon_n";

enum class Action
{
    None,
    QuickBattle,
    Restart
};

Action pending = Action::None; // chosen in the window, done after the window is closed
bool leaving = false;          // the battle is to be closed without deciding it, to be started again
bool answerYes = false;        // the question was already asked: answer the installed plugin's own question
bool answered = false;

template <typename T> T &Field(void *object, const DWORD offset)
{
    return *reinterpret_cast<T *>(static_cast<BYTE *>(object) + offset);
}

bool InstanceExists(LPCSTR name)
{
    return globalPatcher && globalPatcher->GetInstance(name) != nullptr;
}

void ResetState()
{
    pending = Action::None;
    leaving = false;
    answerYes = false;
}

// ------------------------------------------------------------------------------------------------- the health bar switch
// The health bar plugin keeps { vtable, its patcher instance, ..., [18] BOOL enabled, BOOL held, int scanCode, int vKey,
// float fill, loss, saturation, height } either in its data section or on the heap. The builds of 2025-02, 2025-09 and
// 2026-05 were read: the layout is the same. The object is recognised by the plugin's own patcher instance.
namespace healthBar
{
constexpr DWORD ENABLED = 0x18;
constexpr LPCSTR INI = "Runtime/game_enhancement_mod.ini";

BOOL *enabled = nullptr;
H3DlgCustomButton *checkBox = nullptr;
H3DlgButton_proc detailsProc = nullptr;

bool Readable(const void *address, const size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    if (reinterpret_cast<DWORD>(address) < 0x10000 || !VirtualQuery(address, &info, sizeof(info)) ||
        info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || info.Protect == PAGE_EXECUTE)
        return false;
    return static_cast<const BYTE *>(address) + size <= static_cast<const BYTE *>(info.BaseAddress) + info.RegionSize;
}

bool Between(const float value, const float low, const float high)
{
    return value >= low && value <= high; // also false for NaN
}

// The object's "enabled" if this is really the health bar object, otherwise null.
BOOL *EnabledOf(BYTE *object, const DWORD instance, const DWORD moduleBase, const DWORD moduleEnd)
{
    if (!Readable(object, 0x38) || Field<DWORD>(object, 4) != instance)
        return nullptr;
    const DWORD vtable = Field<DWORD>(object, 0);
    if (vtable <= moduleBase || vtable >= moduleEnd)
        return nullptr;
    const DWORD *settings = reinterpret_cast<DWORD *>(object + ENABLED);
    const float *values = reinterpret_cast<float *>(object + ENABLED + 16);
    if (settings[0] > 1 || settings[1] > 1 || settings[2] > 0x1FF || settings[3] > 0xFF)
        return nullptr;
    for (int i = 0; i < 3; ++i)
        if (!Between(values[i], 0.0f, 10.0f))
            return nullptr;
    return Between(values[3], -100.0f, 100.0f) ? reinterpret_cast<BOOL *>(object + ENABLED) : nullptr;
}

// Looks for the object from any address inside the plugin (the click function of its button).
BOOL *Find(const void *insidePlugin)
{
    const DWORD instance = reinterpret_cast<DWORD>(globalPatcher->GetInstance(HEALTH_INSTANCE));
    MEMORY_BASIC_INFORMATION info;
    if (!instance || !insidePlugin || !VirtualQuery(insidePlugin, &info, sizeof(info)) || !info.AllocationBase)
        return nullptr;
    BYTE *base = static_cast<BYTE *>(info.AllocationBase);
    if (!Readable(base, sizeof(IMAGE_DOS_HEADER)))
        return nullptr;
    const auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || !Readable(base + dos->e_lfanew, sizeof(IMAGE_NT_HEADERS32)))
        return nullptr;
    const auto *headers = reinterpret_cast<IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    if (headers->Signature != IMAGE_NT_SIGNATURE)
        return nullptr;
    const DWORD moduleBase = reinterpret_cast<DWORD>(base);
    const DWORD moduleEnd = moduleBase + headers->OptionalHeader.SizeOfImage;

    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(headers);
    for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE))
            continue;
        BYTE *begin = base + section->VirtualAddress;
        for (DWORD offset = 0; offset + 4 <= section->Misc.VirtualSize; offset += 4)
        {
            BYTE *cell = begin + offset;
            if (!(offset & 0xFFF) && !Readable(cell, 4))
            {
                offset += 0xFFC; // skip a page that is not there
                continue;
            }
            const DWORD value = Field<DWORD>(cell, 0);
            BOOL *found = nullptr;
            if (value == instance && offset >= 4)
                found = EnabledOf(cell - 4, instance, moduleBase, moduleEnd);
            else if (value > 0x10000 && !(value & 3) && (value < moduleBase || value >= moduleEnd))
                found = EnabledOf(reinterpret_cast<BYTE *>(value), instance, moduleBase, moduleEnd);
            if (found)
                return found;
        }
    }
    return nullptr;
}

void ShowState()
{
    if (!checkBox || !enabled)
        return;
    const int frame = *enabled ? 1 : 0;
    checkBox->SetFrame(frame);
    checkBox->SetClickFrame(frame);
    checkBox->Draw();
    checkBox->Refresh();
}

INT32 __fastcall CheckBoxProc(H3Msg *msg)
{
    if (msg->IsLeftClick())
    {
        *enabled = !*enabled;
        // the same place where the plugin itself keeps the setting
        Era::WriteStrToIni("enabled", *enabled ? "1" : "0", "CombatHints", INI);
        Era::SaveIni(INI);
        ShowState();
    }
    else if (msg->IsRightClick())
        H3Messagebox::RMB(optText::Get(optText::HEALTH_HINT));
    return 1;
}

// The details window has the same switch: show its state again when it closes.
INT32 __fastcall DetailsProc(H3Msg *msg)
{
    const bool click = msg->IsLeftClick() != FALSE;
    const INT32 result = detailsProc ? detailsProc(msg) : 1;
    if (click)
        ShowState();
    return result;
}
} // namespace healthBar

// ------------------------------------------------------------------------------------------------------ the two buttons
// Whether the game can load a DEF. It reads them only from its LOD / PAC archives, never from a loose file, and a window
// item with a missing DEF would crash it. The lookup is the one of API_ErmFunctions (GraphicsResources.cpp).
bool DefExists(LPCSTR name)
{
    auto *cached = H3ResourceManager::Get()->FindItem(name);
    if (cached && cached->data.m_item)
        return true;
    const int version = **reinterpret_cast<int **>(0x69928C);
    if (version < 0 || version > 3)
        return false;
    const int count = IntAt(DwordAt(0x55CA3B) + version * 24);
    const int *indexes = *reinterpret_cast<int **>(DwordAt(0x55CA34) + version * 24);
    const DWORD lods = DwordAt(0x55CA56) - 4;
    for (int i = 0; i < count; ++i)
        if (reinterpret_cast<H3Lod *>(lods + indexes[i] * sizeof(H3Lod))->FindFileInLod(name))
            return true;
    return false;
}

// One side is played here and the other one is not a person: the condition of the Q key.
bool CanQuickBattle(const H3CombatManager *combat)
{
    return combat && (combat->isNotAI[0] != 0) != (combat->isNotAI[1] != 0);
}

// The battle replay plugin refuses a battle between two people in a network game.
bool IsNetworkDuel(const H3CombatManager *combat)
{
    return IntAt(NETWORK_GAME) && combat->isNotAI[0] && combat->isNotAI[1];
}

bool CanRestart(const H3CombatManager *combat)
{
    return combat && InstanceExists(REPLAY_INSTANCE) && !IsNetworkDuel(combat);
}

// The question of a button or its key; also says when the thing is not possible.
bool Ask(const bool possible, const optText::Entry &question, const optText::Entry &notPossible)
{
    if (possible)
        return H3Messagebox::Choice(optText::Get(question)) != FALSE;
    H3Messagebox::Show(optText::Get(notPossible));
    return false;
}

INT32 CloseWindow(H3Msg *msg)
{
    P_WindowManager->resultItemID = ID_CLOSE;
    msg->command = static_cast<eMsgCommand>(0x200);
    msg->subtype = static_cast<eMsgSubtype>(10);
    msg->itemId = ID_CLOSE;
    return 2;
}

INT32 OnButton(H3Msg *msg, const Action action, const bool possible, const optText::Entry &question,
               const optText::Entry &notPossible, const optText::Entry &hint)
{
    if (msg->IsRightClick())
        H3Messagebox::RMB(optText::Get(hint));
    else if (msg->IsLeftClick() && Ask(possible, question, notPossible))
    {
        pending = action;
        return CloseWindow(msg);
    }
    return 1;
}

INT32 __fastcall QuickProc(H3Msg *msg)
{
    return OnButton(msg, Action::QuickBattle, CanQuickBattle(P_CombatManager->Get()), optText::QUICK_QUESTION,
                    optText::QUICK_NOT_POSSIBLE, optText::QUICK_HINT);
}

INT32 __fastcall RestartProc(H3Msg *msg)
{
    return OnButton(msg, Action::Restart, CanRestart(P_CombatManager->Get()), optText::RESTART_QUESTION,
                    optText::RESTART_NOT_POSSIBLE, optText::RESTART_HINT);
}

// --------------------------------------------------------------------------------------------------- the window's layout
struct Window
{
    H3BaseDlg *dlg;

    template <typename Test> H3DlgItem *Find(Test test) const
    {
        auto &items = dlg->GetList();
        for (UINT i = 0; i < items.Count(); ++i)
            if (items[i] && test(items[i]))
                return items[i];
        return nullptr;
    }
    H3DlgItem *ById(const int id) const
    {
        return Find([id](H3DlgItem *item) { return Field<WORD>(item, 0x10) == id; });
    }
};

bool Near(const int a, const int b, const int distance)
{
    return a - b <= distance && b - a <= distance;
}

// Not drawn and not clickable any more. The item stays in the window: the DEFAULT button still writes to it.
void Hide(H3DlgItem *item)
{
    if (item)
        Field<WORD>(item, 0x16) &= ~6;
}

void Move(H3DlgItem *item, const int x, const int y)
{
    if (item)
    {
        item->SetX(static_cast<UINT16>(x));
        item->SetY(static_cast<UINT16>(y));
    }
}

bool IsHealthButton(H3DlgItem *item)
{
    if (Field<DWORD>(item, 0) != CUSTOM_BUTTON_VTABLE)
        return false;
    void *def = Field<void *>(item, 0x30);
    return def && !lstrcmpiA(&Field<char>(def, 4), HEALTH_BUTTON_DEF);
}

void HideRow(const Window &window, H3DlgItem *box)
{
    if (!box)
        return;
    Hide(window.Find([box](H3DlgItem *item) {
        return item != box && Near(item->GetY(), box->GetY(), 4) && item->GetX() > box->GetX() + 20 &&
               item->GetX() < box->GetX() + 60;
    }));
    Hide(box);
}

void ArrangeHealthRow(const Window &window)
{
    H3DlgItem *all = window.ById(ID_INFO_ALL);
    H3DlgItem *button = window.Find(IsHealthButton);
    if (!all || !button)
        return; // no health bar plugin: the two old rows stay

    const int left = all->GetX(), top = all->GetY();
    const int buttonX = button->GetX(), buttonY = button->GetY();
    H3DlgItem *frame = window.Find([=](H3DlgItem *item) {
        return item != button && item->GetX() == buttonX - 1 && item->GetY() == buttonY - 1;
    });
    H3DlgItem *oldLabel = window.Find([=](H3DlgItem *item) {
        return item->GetX() == buttonX && Near(item->GetY(), buttonY - 38, 6) && item->GetHeight() >= 30;
    });

    HideRow(window, all);
    HideRow(window, window.ById(ID_INFO_SPELLS));
    Hide(oldLabel);
    Move(frame, left + 129, top + 7);
    Move(button, left + 130, top + 8);

    auto &proc = Field<H3DlgButton_proc>(button, 0x68);
    if (!healthBar::enabled)
        healthBar::enabled = healthBar::Find(reinterpret_cast<const void *>(proc));
    if (healthBar::enabled)
    {
        const int state = *healthBar::enabled ? 1 : 0;
        healthBar::checkBox =
            H3DlgCustomButton::Create(left, top + 10, ID_HEALTH, CHECKBOX_DEF, healthBar::CheckBoxProc, state, state);
        window.dlg->AddItem(healthBar::checkBox);
        healthBar::detailsProc = proc;
        proc = healthBar::DetailsProc;
    }
    window.dlg->AddItem(H3DlgText::Create(left + 37, top + 10, 90, 24, optText::Get(optText::HEALTH_LABEL),
                                          NH3Dlg::Text::MEDIUM, 1, -1, 4));
}

void AddButton(const Window &window, const int x, const int y, const int id, LPCSTR def, H3DlgButton_proc proc,
               const eVKey key)
{
    if (!DefExists(def))
        return;
    auto *button = H3DlgCustomButton::Create(x, y, id, def, proc, 0, 1);
    button->AddHotkey(static_cast<INT32>(key));
    window.dlg->AddItem(button);
}

void ArrangeButtons(const Window &window)
{
    H3DlgItem *def = window.ById(ID_DEFAULT), *firstRow = window.ById(ID_AUTO_CREATURES);
    if (!def || !firstRow)
        return;
    const int quickX = firstRow->GetX() + 111, quickY = firstRow->GetY() + 6;
    int restartX = def->GetX() - 111, restartY = def->GetY();
    if (restartX < firstRow->GetX() - 8) // the small window without HD mod: no free place beside DEFAULT
    {
        restartX = quickX;
        restartY = quickY + 54;
    }
    AddButton(window, quickX, quickY, ID_QUICK, QUICK_DEF, QuickProc, eVKey::H3VK_Q);
    AddButton(window, restartX, restartY, ID_RESTART, RESTART_DEF, RestartProc, eVKey::H3VK_B);
    if (Field<DWORD>(def, 0) == BUTTON_VTABLE) // the only button of the window without a key
        static_cast<H3DlgDefButton *>(def)->AddHotkey(static_cast<INT32>(eVKey::H3VK_D));
}

// The rows for it are gone, so the banner is always the full one.
void UseFullUnitInfo()
{
    if (!InstanceExists(NEW_OPTIONS_INSTANCE) && InstanceExists(HEALTH_INSTANCE))
        IntAt(UNIT_INFO_LEVEL) = 1;
}

void __stdcall OptionsWindow(HiHook *h, H3BaseDlg *dlg)
{
    pending = Action::None;
    UseFullUnitInfo();
    if (dlg)
    {
        const Window window{dlg};
        ArrangeHealthRow(window);
        ArrangeButtons(window);
    }
    THISCALL_1(void, h->GetDefaultFunc(), dlg);
    healthBar::checkBox = nullptr; // deleted with the window
    UseFullUnitInfo();             // DEFAULT may have changed it
}

// --------------------------------------------------------------------------------------------------------- quick battle
// Presses Q for the player. The plugins differ in what they do about the heroes' spells during the rest of the battle,
// so the installed one does its own work; only its question is answered, because it was asked already (with our text).
void QuickBattle(H3CombatManager *combat)
{
    DWORD function = PLAYER_MESSAGE;
    if (ByteAt(PLAYER_MESSAGE_CALL) == 0xE8)
        function = PLAYER_MESSAGE_CALL + 5 + DwordAt(PLAYER_MESSAGE_CALL + 1);

    H3Msg key;
    memset(&key, 0, sizeof(key));
    key.command = eMsgCommand::KEY_DOWN;
    key.subtype = static_cast<eMsgSubtype>(eVKey::H3VK_Q);
    answerYes = true;
    answered = false;
    THISCALL_2(int, function, combat, &key);
    answerYes = false;
    if (!answered && !IntAt(QUICK_COMBAT))
        H3Messagebox::Show(optText::Get(optText::QUICK_NOT_POSSIBLE));
}

void __stdcall MessageBoxHook(HiHook *h, LPCSTR text, int type, int x, int y, int type1, int sub1, int type2, int sub2,
                              int par, int time, int type3, int sub3)
{
    if (answerYes && type == 2)
    {
        answered = true;
        P_WindowManager->resultItemID = 30725; // OK
        return;
    }
    FASTCALL_12(void, h->GetDefaultFunc(), text, type, x, y, type1, sub1, type2, sub2, par, time, type3, sub3);
}

// ------------------------------------------------------------------------------------------------------ battle restart
// The battle replay plugin keeps a copy of heroes, armies, commanders and gold from before the battle, and starts the
// battle again from it when its button on the results window was pressed. Its click function is told so directly; no
// results window is opened.
bool RequestReplay()
{
    H3Msg click;
    memset(&click, 0, sizeof(click));
    click.command = static_cast<eMsgCommand>(0x200);
    click.subtype = eMsgSubtype::LBUTTON_CLICK;
    click.itemId = ID_REPLAY;
    return THISCALL_1(int, RESULTS_PROC, &click) == 2 && static_cast<int>(click.subtype) == 10;
}

void Restart()
{
    leaving = RequestReplay();
    if (!leaving)
        H3Messagebox::Show(optText::Get(optText::RESTART_NOT_POSSIBLE));
}

bool IsRestartKey(const H3CombatManager *combat, const H3Msg *msg)
{
    return msg->command == eMsgCommand::KEY_DOWN && static_cast<int>(msg->subtype) == static_cast<int>(eVKey::H3VK_B) &&
           !msg->IsAltPressed() && !msg->IsCtrlPressed() && !msg->IsShiftPressed() && !IsNetworkDuel(combat);
}

int __stdcall PlayerMessage(HiHook *h, H3CombatManager *combat, H3Msg *msg)
{
    if (combat && msg && IsRestartKey(combat, msg))
    {
        if (Ask(CanRestart(combat), optText::RESTART_QUESTION, optText::RESTART_NOT_POSSIBLE))
            Restart();
        return 1;
    }

    const int result = THISCALL_2(int, h->GetDefaultFunc(), combat, msg);
    const Action action = pending;
    pending = Action::None;
    if (action == Action::QuickBattle)
        QuickBattle(combat);
    else if (action == Action::Restart)
        Restart();
    return result;
}

// Leaves the battle loop without deciding the battle: combatManager::checkWin (0x475C20) sends the same message after
// doVictory (0x476DA0), and the game itself skips doVictory this way when a network player is lost. So there is no
// experience, loot, raised skeletons, results window or music of a lost battle; the battle screen closes
// (combatManager::close, 0x462E40, frees everything), the replay plugin skips what follows a battle (0x4ADFE8) and
// opens the battle again.
int __stdcall BattleLoop(HiHook *h, H3CombatManager *combat, H3Msg *msg)
{
    const int result = THISCALL_2(int, h->GetDefaultFunc(), combat, msg);
    if (!leaving || !combat || !msg)
        return result;
    leaving = false;
    combat->winnerSide = combat->isNotAI[0] ? 0 : 1; // not used; a defined value that costs the player nothing
    msg->command = static_cast<eMsgCommand>(0x4000);
    msg->subtype = static_cast<eMsgSubtype>(1);
    return 2;
}

// ------------------------------------------------------------------------------------------------------------- install
void __stdcall OnNewBattleOrGame(Era::TEvent *)
{
    ResetState();
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetState();
    UseFullUnitInfo();
}

} // namespace

void battleOptions::Install(PatcherInstance *pi)
{
    pi->WriteHiHook(OPTIONS_DO_MODAL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(OptionsWindow));
    pi->WriteHiHook(BATTLE_LOOP, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(BattleLoop));
    pi->WriteHiHook(PLAYER_MESSAGE, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(PlayerMessage));
    pi->WriteHiHook(MESSAGE_BOX, SPLICE_, EXTENDED_, FASTCALL_, reinterpret_cast<void *>(MessageBoxHook));

    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnNewBattleOrGame, "OnAfterBattleUniversal");
    Era::RegisterHandler(OnNewBattleOrGame, "OnBattleReplay");
    Era::RegisterHandler(OnNewBattleOrGame, "OnGameEnter");
    Era::RegisterHandler(OnNewBattleOrGame, "OnGameLeave");
}
