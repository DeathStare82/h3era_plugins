#include "BattleOptions.h"
#include "OptText.h"

#include <cstring>
#include <initializer_list>
#include <utility>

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
constexpr DWORD GAME_TYPE = 0x698A40; // 3: hot seat
constexpr int NEW_GAME_QUESTION = 69; // GenrlTxt.txt line 69 (H3API counts from 1): the question of N on the adventure
                                      // map, which the game reads as row 68 at 0x4092E0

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
constexpr int ID_COVER = 31054;
constexpr int BUTTON_GAP = 12; // between the health bar label and its details button

constexpr DWORD BUTTON_VTABLE = 0x63BB54;
constexpr DWORD CUSTOM_BUTTON_VTABLE = 0x63BBBC;
constexpr DWORD TEXT_VTABLE = 0x642DC0;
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
// Three plugins have drawn the health bar over the years, and each is switched in its own way:
// - the Gameplay plugin of ERA 2.213 - 2.268 exports GetState / SetState (cdecl) and puts the details button (HpSttngs)
//   into this window;
// - ERA_SystemOptionsExtension of ERA 2.268 and later exports GetOptionValue / SetOptionValue (stdcall) with the
//   option "Combat.ShowCreatureHealthBar"; it saves the option itself;
// - the Gameplay plugin of ERA 2.160 exports nothing: its object is looked for in its memory. It keeps
//   { vtable, its patcher instance, ..., [18] BOOL enabled, BOOL held, int scanCode, int vKey, float fill, loss,
//   saturation, height }.
// Whatever is installed is switched together, so that the bar really goes on and off.
namespace healthBar
{
constexpr DWORD ENABLED = 0x18;
constexpr LPCSTR INI = "Runtime/game_enhancement_mod.ini"; // where the Gameplay plugin keeps its switch
constexpr LPCSTR OPTION = "Combat.ShowCreatureHealthBar";
constexpr LPCSTR OPTIONS_MODULE = "ERA_SystemOptionsExtension.era";

using GetStateFunc = void(__cdecl *)(int *, int *);
using SetStateFunc = BOOL(__cdecl *)(int, int);
using GetOptionFunc = INT(__stdcall *)(LPCSTR);
using SetOptionFunc = INT(__stdcall *)(LPCSTR, INT);

GetStateFunc getState = nullptr;
SetStateFunc setState = nullptr;
GetOptionFunc getOption = nullptr;
SetOptionFunc setOption = nullptr;
BOOL *scanned = nullptr;
bool resolved = false;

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

// Looks for the object in the writable sections of the plugin's module.
BOOL *Find(BYTE *base)
{
    const DWORD instance = reinterpret_cast<DWORD>(globalPatcher->GetInstance(HEALTH_INSTANCE));
    if (!instance || !base || !Readable(base, sizeof(IMAGE_DOS_HEADER)))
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

HMODULE ModuleOf(const void *address)
{
    HMODULE module = nullptr;
    if (address)
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module);
    return module;
}

// buttonProc: the click function of the details button, if there is one; it tells which plugin put the button.
void Resolve(const void *buttonProc)
{
    if (resolved)
        return;
    resolved = true;

    const HMODULE owner = ModuleOf(buttonProc);
    if (owner)
    {
        auto get = reinterpret_cast<GetStateFunc>(GetProcAddress(owner, "GetState"));
        auto set = reinterpret_cast<SetStateFunc>(GetProcAddress(owner, "SetState"));
        if (get && set)
        {
            getState = get;
            setState = set;
        }
    }
    for (const HMODULE module : {owner, GetModuleHandleA(OPTIONS_MODULE)})
    {
        if (!module || getOption)
            continue;
        auto get = reinterpret_cast<GetOptionFunc>(GetProcAddress(module, "GetOptionValue"));
        auto set = reinterpret_cast<SetOptionFunc>(GetProcAddress(module, "SetOptionValue"));
        if (get && set && get(OPTION) >= 0)
        {
            getOption = get;
            setOption = set;
        }
    }
    if (owner && !getState && InstanceExists(HEALTH_INSTANCE))
        scanned = Find(reinterpret_cast<BYTE *>(owner));
}

bool Exists()
{
    return getState || getOption || scanned;
}

bool IsOn()
{
    // the plugin that put the details button first: its details window shows its own switch
    if (getState)
    {
        int on = 0;
        getState(&on, nullptr);
        return on != 0;
    }
    if (scanned)
        return *scanned != FALSE;
    return getOption && getOption(OPTION) > 0;
}

void SaveGameplaySwitch(const bool on)
{
    Era::WriteStrToIni("enabled", on ? "1" : "0", "CombatHints", INI);
    Era::SaveIni(INI);
}

void Switch(const bool on)
{
    if (getState)
    {
        int held = 0;
        getState(nullptr, &held);
        setState(on ? 1 : 0, held);
        SaveGameplaySwitch(on);
    }
    else if (scanned)
    {
        *scanned = on ? TRUE : FALSE;
        SaveGameplaySwitch(on);
    }
    if (getOption)
        setOption(OPTION, on ? 1 : 0); // also saves the option
}

void ShowState()
{
    if (!checkBox || !Exists())
        return;
    const int frame = IsOn() ? 1 : 0; // frame 1 of sysopchk.def is the tick, frame 0 the red circle
    checkBox->SetFrame(frame);
    checkBox->SetClickFrame(frame);
    checkBox->Draw();
    checkBox->Refresh();
}

INT32 __fastcall CheckBoxProc(H3Msg *msg)
{
    if (msg->IsLeftClick())
    {
        Switch(!IsOn());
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

bool IsText(H3DlgItem *item)
{
    return item && Field<DWORD>(item, 0) == TEXT_VTABLE;
}

const char *TextOf(H3DlgItem *text)
{
    const char *string = Field<const char *>(text, 0x34); // H3String at 0x30: { flag, chars, length, capacity }
    return string ? string : "";
}

bool IsBlank(const char *text)
{
    for (; *text; ++text)
        if (static_cast<BYTE>(*text) > ' ')
            return false;
    return true;
}

int TextWidth(H3DlgItem *text)
{
    const char *string = TextOf(text);
    H3Font *font = Field<H3Font *>(text, 0x40);
    int width = font ? font->GetMaxLineWidth(string) : 0;
    if (width <= 0 || width > 200)
        width = 7 * lstrlenA(string);
    return width;
}

void SetWidth(H3DlgItem *item, const int width)
{
    Field<INT16>(item, 0x1C) = static_cast<INT16>(width);
}

// The text of a row: right of its box, on the same height.
H3DlgItem *RowText(const Window &window, H3DlgItem *box)
{
    if (!box)
        return nullptr;
    return window.Find([box](H3DlgItem *item) {
        return item != box && Near(item->GetY(), box->GetY(), 4) && item->GetX() > box->GetX() + 20 &&
               item->GetX() < box->GetX() + 60;
    });
}

// --------------------------------------------------------------------------------- a piece of the window's picture
// The empty boxes of the two old rows are drawn in the window's picture itself. They are covered with a copy of the
// picture from a place beside them, where there is only the leather. The copy is made with the game's own drawing
// functions, so it works for the 8 bit picture of the game and for the 16 / 32 bit pictures of HD mod.
namespace cover
{
constexpr DWORD PCX_ITEM_VTABLE = 0x63BA94;
constexpr DWORD PCX16_ITEM_VTABLE = 0x63BACC;
constexpr DWORD PCX8_VTABLE = 0x63BA14;
constexpr DWORD PCX16_VTABLE = 0x63B9C8;
constexpr DWORD PCX24_VTABLE = 0x63B9F4;
constexpr DWORD PCX8_TO_16 = 0x44FA80;
constexpr DWORD PCX16_TO_16 = 0x44DF80;
constexpr DWORD PCX24_TO_16 = 0x44ECE0;

H3DlgItem *item = nullptr;
H3LoadedPcx16 *copy = nullptr;

bool Inside(H3DlgItem *picture, const int x, const int y, const int w, const int h)
{
    return x >= picture->GetX() && y >= picture->GetY() && x + w <= picture->GetX() + picture->GetWidth() &&
           y + h <= picture->GetY() + picture->GetHeight();
}

// Covers (x, y, w, h) with the picture that is shift pixels to the right of it.
bool Make(const Window &window, const int x, const int y, const int w, const int h, const int shift)
{
    H3DlgItem *picture = window.Find([=](H3DlgItem *it) {
        const DWORD vtable = Field<DWORD>(it, 0);
        return (vtable == PCX_ITEM_VTABLE || vtable == PCX16_ITEM_VTABLE) && Field<void *>(it, 0x30) &&
               Inside(it, x, y, w, h) && Inside(it, x + shift, y, w, h);
    });
    if (!picture)
        return false;
    void *pcx = Field<void *>(picture, 0x30);
    const DWORD type = Field<DWORD>(pcx, 0);
    const int px = x + shift - picture->GetX(), py = y - picture->GetY();
    if (type != PCX8_VTABLE && type != PCX16_VTABLE && type != PCX24_VTABLE)
        return false;
    if (px < 0 || py < 0 || px + w > Field<INT32>(pcx, 0x24) || py + h > Field<INT32>(pcx, 0x28))
        return false;

    H3LoadedPcx16 *piece = H3LoadedPcx16::Create(w, h);
    if (!piece)
        return false;
    if (!piece->buffer)
    {
        piece->Destroy(TRUE);
        return false;
    }
    Field<INT32>(piece, 0x18) = -1; // a picture without a name: the window must not release it
    if (type == PCX8_VTABLE)
        THISCALL_9(VOID, PCX8_TO_16, pcx, px, py, w, h, piece, 0, 0, FALSE);
    else if (type == PCX16_VTABLE)
        THISCALL_12(VOID, PCX16_TO_16, pcx, px, py, w, h, piece->buffer, 0, 0, piece->width, piece->height,
                    piece->scanlineSize, FALSE);
    else
        THISCALL_11(VOID, PCX24_TO_16, pcx, px, py, w, h, piece->buffer, 0, 0, piece->width, piece->height,
                    piece->scanlineSize);

    H3DlgPcx16 *shown = H3DlgPcx16::Create(x, y, w, h, ID_COVER, nullptr);
    if (!shown)
    {
        piece->Destroy(TRUE);
        return false;
    }
    shown->SetPcx(piece);
    window.dlg->AddItem(shown);
    item = shown;
    copy = piece;
    return true;
}

// After the window: the item no longer shows the copy, and the copy is freed.
void Release()
{
    if (item)
        Field<void *>(item, 0x30) = nullptr;
    if (copy)
        copy->Destroy(TRUE);
    item = nullptr;
    copy = nullptr;
}
} // namespace cover

// The DEF of the old "all statistics" box (the game's sysopchk.def), so that the new box looks the same.
LPCSTR BoxDef(H3DlgItem *box)
{
    void *def = box ? Field<void *>(box, 0x30) : nullptr;
    LPCSTR name = def ? &Field<char>(def, 4) : nullptr;
    return name && *name && DefExists(name) ? name : CHECKBOX_DEF;
}

// The two unit information rows become one row: [box] health bar [details button].
void ArrangeHealthRow(const Window &window)
{
    H3DlgItem *all = window.ById(ID_INFO_ALL), *spells = window.ById(ID_INFO_SPELLS);
    H3DlgItem *button = window.Find(IsHealthButton);
    healthBar::Resolve(button ? reinterpret_cast<const void *>(Field<H3DlgButton_proc>(button, 0x68)) : nullptr);
    if (!all || (!button && !healthBar::Exists()))
        return; // no health bar: the two old rows stay

    const int left = all->GetX(), top = all->GetY();
    const int gap = spells && spells->GetY() > top ? spells->GetY() - top : 30;
    H3DlgItem *allText = RowText(window, all);
    Hide(all);
    Hide(spells);
    Hide(RowText(window, spells));

    // Both empty boxes covered: the row goes between them. Otherwise it takes the place of the first row.
    const bool covered = cover::Make(window, left - 3, top - 3, 38, gap + 31, 44);
    const int rowY = covered ? top + gap / 2 : top; // the top of the 24 pixel high row

    LPCSTR boxDef = BoxDef(all);
    if (healthBar::Exists() && DefExists(boxDef))
    {
        const int state = healthBar::IsOn() ? 1 : 0;
        healthBar::checkBox =
            H3DlgCustomButton::Create(left, rowY, ID_HEALTH, boxDef, healthBar::CheckBoxProc, state, state);
        window.dlg->AddItem(healthBar::checkBox);
    }

    // The label is the text of the old first row, so it has the same letters; a new one if that is not a text.
    H3DlgItem *label = allText;
    if (IsText(label))
    {
        static_cast<H3DlgText *>(label)->SetText(optText::Get(optText::HEALTH_LABEL));
        Move(label, left + 37, rowY);
    }
    else
    {
        Hide(allText);
        label = H3DlgText::Create(left + 37, rowY, 90, 24, optText::Get(optText::HEALTH_LABEL), NH3Dlg::Text::MEDIUM,
                                  1, -1, 4);
        window.dlg->AddItem(label);
    }
    const int labelWidth = TextWidth(label);

    if (button)
    {
        const int buttonX = button->GetX(), buttonY = button->GetY();
        H3DlgItem *frame = window.Find([=](H3DlgItem *item) {
            return item != button && item->GetX() == buttonX - 1 && item->GetY() == buttonY - 1;
        });
        Hide(window.Find([=](H3DlgItem *item) { // the plugin's own title above the button
            return item->GetX() == buttonX && Near(item->GetY(), buttonY - 38, 6) && item->GetHeight() >= 30;
        }));
        const int x = left + 37 + labelWidth + BUTTON_GAP;
        const int y = rowY + 12 - button->GetHeight() / 2;
        Move(frame, x - 1, y - 1);
        Move(button, x, y);
        SetWidth(label, x - 2 - label->GetX()); // the label ends where the button starts

        auto &proc = Field<H3DlgButton_proc>(button, 0x68);
        if (healthBar::Exists() && proc != healthBar::DetailsProc)
        {
            healthBar::detailsProc = proc;
            proc = healthBar::DetailsProc;
        }
    }
}

// The three bars on the left have titles: animation speed, music, sound effects. The game takes the last two from
// rows 395 and 396 of GenrlTxt.txt (counted from 0, 0x46E77E); where those are empty, the json text is put in.
void FillVolumeTitles(const Window &window)
{
    auto &items = window.dlg->GetList();
    for (UINT i = 0; i < items.Count(); ++i)
    {
        H3DlgItem *first = items[i];
        if (!IsText(first) || IsBlank(TextOf(first)) || first->GetWidth() < 120)
            continue;
        // the titles of the same place and size, from the top: animation speed, music, sound effects
        H3DlgItem *titles[3] = {first, nullptr, nullptr};
        int count = 1;
        for (UINT j = 0; j < items.Count(); ++j)
        {
            H3DlgItem *item = items[j];
            if (item == first || !IsText(item) || item->GetX() != first->GetX() ||
                item->GetWidth() != first->GetWidth() || item->GetHeight() != first->GetHeight())
                continue;
            if (count == 3 || item->GetY() <= first->GetY())
            {
                count = 0; // not the group of the animation speed title
                break;
            }
            titles[count++] = item;
        }
        if (count != 3)
            continue;
        if (titles[1]->GetY() > titles[2]->GetY())
            std::swap(titles[1], titles[2]);
        if (IsBlank(TextOf(titles[1])))
            static_cast<H3DlgText *>(titles[1])->SetText(optText::Get(optText::MUSIC_TITLE));
        if (IsBlank(TextOf(titles[2])))
            static_cast<H3DlgText *>(titles[2])->SetText(optText::Get(optText::SOUND_TITLE));
        return;
    }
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
        FillVolumeTitles(window);
    }
    THISCALL_1(void, h->GetDefaultFunc(), dlg);
    healthBar::checkBox = nullptr; // deleted with the window
    cover::Release();
    UseFullUnitInfo(); // DEFAULT may have changed it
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

// N: the same as N on the adventure map (advManager::processKeyPress, 0x4092CC): the game's own question and then the
// screen of a new game (the map sets command 101 = PAGE_NEW_GAME). ERA leaves the battle and every window for it, as
// the L key of ERA_SystemOptionsExtension does for loading a game. Ctrl+N does not ask, like Ctrl+L.
// game::isMultiplayer (0x4CE950): the map's N does nothing in a network or hot seat game
bool IsMultiplayer()
{
    return IntAt(NETWORK_GAME) || IntAt(GAME_TYPE) == 3;
}

bool IsNewGameKey(const H3Msg *msg)
{
    return msg->command == eMsgCommand::KEY_DOWN && static_cast<int>(msg->subtype) == static_cast<int>(eVKey::H3VK_N) &&
           !msg->IsAltPressed() && !msg->IsShiftPressed() && !IsMultiplayer();
}

void NewGame(const H3Msg *msg)
{
    if (msg->IsCtrlPressed() || H3Messagebox::Choice(P_GeneralText->GetText(NEW_GAME_QUESTION)))
        Era::FastQuitToGameMenu(Era::EGameMenuTarget::PAGE_NEW_GAME);
}

int __stdcall PlayerMessage(HiHook *h, H3CombatManager *combat, H3Msg *msg)
{
    if (combat && msg && IsRestartKey(combat, msg))
    {
        if (Ask(CanRestart(combat), optText::RESTART_QUESTION, optText::RESTART_NOT_POSSIBLE))
            Restart();
        return 1;
    }
    if (combat && msg && IsNewGameKey(msg))
    {
        NewGame(msg);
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
