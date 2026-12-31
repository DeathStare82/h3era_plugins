#include "BattleOptions.h"
#include "OptText.h"

#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <initializer_list>
#include <vector>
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
constexpr int BUTTON_GAP = 12;  // between the health bar label and its details button
constexpr int COVER_SHIFT = 90; // where the leather for the two empty boxes is taken from: 90 pixels to the right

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
bool newGame = false;          // N was answered: leave for the new game screen after this step of the battle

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
    newGame = false;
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

// The PE headers of a module in memory, if base really is the start of one.
const IMAGE_NT_HEADERS32 *Headers(BYTE *base)
{
    if (!base || !Readable(base, sizeof(IMAGE_DOS_HEADER)))
        return nullptr;
    const auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000 ||
        !Readable(base + dos->e_lfanew, sizeof(IMAGE_NT_HEADERS32)))
        return nullptr;
    const auto *headers = reinterpret_cast<IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    return headers->Signature == IMAGE_NT_SIGNATURE ? headers : nullptr;
}

// The start of the module that holds an address. Windows is asked first; the memory itself second, so that a
// module which Windows does not list is found too.
BYTE *ModuleBaseOf(const void *address)
{
    if (!address)
        return nullptr;
    HMODULE module = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module) &&
        module)
        return reinterpret_cast<BYTE *>(module);
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(address, &info, sizeof(info)) || !info.AllocationBase)
        return nullptr;
    BYTE *base = static_cast<BYTE *>(info.AllocationBase);
    return Headers(base) ? base : nullptr;
}

// A function the module exports, read from its export table (the same as GetProcAddress, also for such modules).
void *ExportOf(BYTE *base, LPCSTR name)
{
    const IMAGE_NT_HEADERS32 *headers = Headers(base);
    if (!headers)
        return nullptr;
    const IMAGE_DATA_DIRECTORY &dir = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || !dir.Size || !Readable(base + dir.VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY)))
        return nullptr;
    const auto *table = reinterpret_cast<IMAGE_EXPORT_DIRECTORY *>(base + dir.VirtualAddress);
    const auto *names = reinterpret_cast<DWORD *>(base + table->AddressOfNames);
    const auto *ordinals = reinterpret_cast<WORD *>(base + table->AddressOfNameOrdinals);
    const auto *functions = reinterpret_cast<DWORD *>(base + table->AddressOfFunctions);
    if (!Readable(names, 4 * table->NumberOfNames) || !Readable(ordinals, 2 * table->NumberOfNames) ||
        !Readable(functions, 4 * table->NumberOfFunctions))
        return nullptr;
    for (DWORD i = 0; i < table->NumberOfNames; ++i)
    {
        const char *exported = reinterpret_cast<const char *>(base + names[i]);
        if (!Readable(exported, 1) || lstrcmpA(exported, name))
            continue;
        if (ordinals[i] >= table->NumberOfFunctions)
            return nullptr;
        const DWORD rva = functions[ordinals[i]];
        if (!rva || (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size))
            return nullptr; // forwarded to another module
        return base + rva;
    }
    return nullptr;
}

// Looks for the object in the writable sections of the plugin's module.
BOOL *Find(BYTE *base)
{
    const DWORD instance = reinterpret_cast<DWORD>(globalPatcher->GetInstance(HEALTH_INSTANCE));
    const IMAGE_NT_HEADERS32 *headers = Headers(base);
    if (!instance || !headers)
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

bool Exists()
{
    return getState || getOption || scanned;
}

// What was found, for the log: { button function, its module, the way the switch was found }.
struct Report
{
    const void *buttonProc = nullptr;
    BYTE *owner = nullptr;
    bool exports = false, option = false, scan = false, instance = false;
} report;

// buttonProc: the click function of the details button, if there is one; it tells which plugin put the button.
// Tried at every opening of the window until the switch is found.
void Resolve(const void *buttonProc)
{
    if (Exists())
        return;
    BYTE *owner = ModuleBaseOf(buttonProc);
    if (owner)
    {
        auto get = reinterpret_cast<GetStateFunc>(ExportOf(owner, "GetState"));
        auto set = reinterpret_cast<SetStateFunc>(ExportOf(owner, "SetState"));
        if (get && set)
        {
            getState = get;
            setState = set;
        }
    }
    BYTE *options = reinterpret_cast<BYTE *>(GetModuleHandleA(OPTIONS_MODULE));
    for (BYTE *module : {owner, options})
    {
        if (!module || getOption)
            continue;
        auto get = reinterpret_cast<GetOptionFunc>(ExportOf(module, "GetOptionValue"));
        auto set = reinterpret_cast<SetOptionFunc>(ExportOf(module, "SetOptionValue"));
        if (get && set && get(OPTION) >= 0)
        {
            getOption = get;
            setOption = set;
        }
    }
    report.instance = InstanceExists(HEALTH_INSTANCE);
    if (owner && !getState && report.instance)
        scanned = Find(owner);
    report.buttonProc = buttonProc;
    report.owner = owner;
    report.exports = getState != nullptr;
    report.option = getOption != nullptr;
    report.scan = scanned != nullptr;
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

// A piece (px, py, w, h) of the window's picture as a 16 / 32 bit picture, drawn by the game's own functions.
H3LoadedPcx16 *Piece(void *pcx, const DWORD type, const int px, const int py, const int w, const int h)
{
    H3LoadedPcx16 *piece = H3LoadedPcx16::Create(w, h);
    if (!piece)
        return nullptr;
    if (!piece->buffer)
    {
        piece->Destroy(TRUE);
        return nullptr;
    }
    Field<INT32>(piece, 0x18) = -1; // a picture without a name: a window must not release it
    if (type == PCX8_VTABLE)
        THISCALL_9(VOID, PCX8_TO_16, pcx, px, py, w, h, piece, 0, 0, FALSE);
    else if (type == PCX16_VTABLE)
        THISCALL_12(VOID, PCX16_TO_16, pcx, px, py, w, h, piece->buffer, 0, 0, piece->width, piece->height,
                    piece->scanlineSize, FALSE);
    else
        THISCALL_11(VOID, PCX24_TO_16, pcx, px, py, w, h, piece->buffer, 0, 0, piece->width, piece->height,
                    piece->scanlineSize);
    return piece;
}

// Pixels of such a picture: 32 bit (HD mod) or 16 bit 565.
bool Wide()
{
    return H3BitMode::Get() == 4;
}

void GetRgb(H3LoadedPcx16 *pcx, const int x, const int y, float rgb[3])
{
    BYTE *row = pcx->buffer + y * pcx->scanlineSize;
    if (Wide())
    {
        const BYTE *p = row + 4 * x; // b, g, r, a
        rgb[0] = p[2], rgb[1] = p[1], rgb[2] = p[0];
        return;
    }
    const WORD v = reinterpret_cast<const WORD *>(row)[x];
    rgb[0] = ((v >> 11) & 31) * 255.0f / 31, rgb[1] = ((v >> 5) & 63) * 255.0f / 63, rgb[2] = (v & 31) * 255.0f / 31;
}

int Channel(const float value, const int top)
{
    const float v = value < 0 ? 0 : value > 255 ? 255 : value;
    return static_cast<int>(v * top / 255 + 0.5f);
}

void SetRgb(H3LoadedPcx16 *pcx, const int x, const int y, const float rgb[3])
{
    BYTE *row = pcx->buffer + y * pcx->scanlineSize;
    if (Wide())
    {
        BYTE *p = row + 4 * x;
        p[2] = static_cast<BYTE>(Channel(rgb[0], 255)), p[1] = static_cast<BYTE>(Channel(rgb[1], 255));
        p[0] = static_cast<BYTE>(Channel(rgb[2], 255));
        return;
    }
    reinterpret_cast<WORD *>(row)[x] =
        static_cast<WORD>((Channel(rgb[0], 31) << 11) | (Channel(rgb[1], 63) << 5) | Channel(rgb[2], 31));
}

// Seamless cover: the leather from the side, with its brightness bent so that it meets the leather around the
// place (the differences on the edge, smoothed along the edge, spread inwards as a membrane: Laplace's equation).
void Blend(H3LoadedPcx16 *result, H3LoadedPcx16 *target, H3LoadedPcx16 *source)
{
    const int W = target->width, H = target->height; // the place and the source, each with a 1 pixel edge
    std::vector<float> d(static_cast<size_t>(W) * H * 3, 0.0f);
    auto at = [&](const int x, const int y, const int c) -> float & { return d[(static_cast<size_t>(y) * W + x) * 3 + c]; };

    // the edge, going round
    std::vector<std::pair<int, int>> ring;
    for (int x = 0; x < W; ++x)
        ring.emplace_back(x, 0);
    for (int y = 1; y < H; ++y)
        ring.emplace_back(W - 1, y);
    for (int x = W - 2; x >= 0; --x)
        ring.emplace_back(x, H - 1);
    for (int y = H - 2; y > 0; --y)
        ring.emplace_back(0, y);
    const int n = static_cast<int>(ring.size());
    std::vector<float> diff(static_cast<size_t>(n) * 3);
    for (int i = 0; i < n; ++i)
    {
        float t[3], s[3];
        GetRgb(target, ring[i].first, ring[i].second, t);
        GetRgb(source, ring[i].first, ring[i].second, s);
        for (int c = 0; c < 3; ++c)
            diff[i * 3 + c] = t[c] - s[c];
    }
    constexpr int SMOOTH = 3;
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 3; ++c)
        {
            float sum = 0;
            for (int k = -SMOOTH; k <= SMOOTH; ++k)
                sum += diff[((i + k + n) % n) * 3 + c];
            at(ring[i].first, ring[i].second, c) = sum / (2 * SMOOTH + 1);
        }

    constexpr int STEPS = 400;
    constexpr float OMEGA = 1.9f;
    for (int step = 0; step < STEPS; ++step)
        for (int y = 1; y < H - 1; ++y)
            for (int x = 1; x < W - 1; ++x)
                for (int c = 0; c < 3; ++c)
                {
                    const float mean = (at(x - 1, y, c) + at(x + 1, y, c) + at(x, y - 1, c) + at(x, y + 1, c)) / 4;
                    at(x, y, c) += OMEGA * (mean - at(x, y, c));
                }

    for (int y = 1; y < H - 1; ++y)
        for (int x = 1; x < W - 1; ++x)
        {
            float s[3];
            GetRgb(source, x, y, s);
            for (int c = 0; c < 3; ++c)
                s[c] += at(x, y, c);
            SetRgb(result, x - 1, y - 1, s);
        }
}

// Covers (x, y, w, h) with the leather that is shift pixels to the right of it.
bool Make(const Window &window, const int x, const int y, const int w, const int h, const int shift)
{
    H3DlgItem *picture = window.Find([=](H3DlgItem *it) {
        const DWORD vtable = Field<DWORD>(it, 0);
        return (vtable == PCX_ITEM_VTABLE || vtable == PCX16_ITEM_VTABLE) && Field<void *>(it, 0x30) &&
               Inside(it, x - 1, y - 1, w + 2, h + 2) && Inside(it, x + shift - 1, y - 1, w + 2, h + 2);
    });
    if (!picture)
        return false;
    void *pcx = Field<void *>(picture, 0x30);
    const DWORD type = Field<DWORD>(pcx, 0);
    const int px = x - picture->GetX(), py = y - picture->GetY();
    if (type != PCX8_VTABLE && type != PCX16_VTABLE && type != PCX24_VTABLE)
        return false;
    if (px < 1 || py < 1 || px + shift + w + 1 > Field<INT32>(pcx, 0x24) || py + h + 1 > Field<INT32>(pcx, 0x28))
        return false;

    H3LoadedPcx16 *piece = Piece(pcx, type, px + shift, py, w, h);
    if (!piece)
        return false;
    H3LoadedPcx16 *target = Piece(pcx, type, px - 1, py - 1, w + 2, h + 2);
    H3LoadedPcx16 *source = Piece(pcx, type, px + shift - 1, py - 1, w + 2, h + 2);
    if (target && source)
        Blend(piece, target, source);
    if (target)
        target->Destroy(TRUE);
    if (source)
        source->Destroy(TRUE);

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

// How wide the text really is on the screen: drawn once on a spare picture with the game's own text function
// (so also with the Korean letters of the font plugin), then the right end of the drawing is looked for.
int DrawnWidth(H3DlgItem *text)
{
    const char *string = TextOf(text);
    H3Font *font = Field<H3Font *>(text, 0x40);
    if (!font || !*string)
        return 0;
    constexpr int W = 260, H = 30;
    H3LoadedPcx16 *canvas = H3LoadedPcx16::Create(W, H);
    if (!canvas)
        return 0;
    int right = -1;
    if (canvas->buffer)
    {
        canvas->FillRectangle(0, 0, W, H, 255, 0, 255);
        canvas->TextDraw(font, string, 0, 0, W, H, eTextColor::REGULAR, eTextAlignment::MIDDLE_LEFT);
        for (int y = 0; y < H; ++y)
            for (int x = W - 1; x > right; --x)
            {
                float rgb[3];
                cover::GetRgb(canvas, x, y, rgb);
                if (rgb[0] < 240 || rgb[1] > 15 || rgb[2] < 240)
                {
                    right = x;
                    break;
                }
            }
    }
    canvas->Destroy(TRUE);
    return right + 1;
}


// The DEF of the old "all statistics" box (the game's sysopchk.def), so that the new box looks the same. The window
// uses it already, so it is surely there.
LPCSTR BoxDef(H3DlgItem *box)
{
    void *def = box ? Field<void *>(box, 0x30) : nullptr;
    if (!def || !healthBar::Readable(def, 0x14))
        return CHECKBOX_DEF;
    const char *name = &Field<char>(def, 4);
    const int length = lstrlenA(name);
    return length > 4 && length <= 12 && !lstrcmpiA(name + length - 4, ".def") ? name : CHECKBOX_DEF;
}

// What happened to the health bar row, written to Runtime\mv_battle_options.log: if the check box does not appear,
// this file tells why. Written at the first opening of the window, and again whenever the switch is not found.
void WriteLog(const bool buttonFound, LPCSTR boxDef, const bool boxMade, const bool covered)
{
    static bool written = false;
    if (written && healthBar::Exists())
        return;
    written = true;
    FILE *file = nullptr;
    if (fopen_s(&file, "Runtime\\mv_battle_options.log", "w") || !file)
        return;
    const auto &r = healthBar::report;
    char path[MAX_PATH] = "?";
    if (r.owner)
        GetModuleFileNameA(reinterpret_cast<HMODULE>(r.owner), path, MAX_PATH);
    fprintf(file, "Combat_MVBattleOptions: health bar row\n");
    fprintf(file, "details button (HpSttngs.def): %s\n", buttonFound ? "found" : "not found");
    fprintf(file, "button function: %p, module: %p %s\n", r.buttonProc, static_cast<void *>(r.owner), path);
    fprintf(file, "instance EraPlugin.CombatHints.daemon_n: %s\n", r.instance ? "yes" : "no");
    fprintf(file, "GetState/SetState: %s, GetOptionValue/SetOptionValue: %s, memory search: %s\n",
            r.exports ? "yes" : "no", r.option ? "yes" : "no", r.scan ? "found" : "no");
    fprintf(file, "switch: %s, state: %s\n", healthBar::Exists() ? "found" : "NOT FOUND",
            healthBar::Exists() ? (healthBar::IsOn() ? "on" : "off") : "-");
    fprintf(file, "check box: %s (%s), empty boxes covered: %s\n", boxMade ? "made" : "not made", boxDef,
            covered ? "yes" : "no");
    fclose(file);
}

// The two unit information rows become one row: [box] health bar [details button].
void ArrangeHealthRow(const Window &window)
{
    H3DlgItem *all = window.ById(ID_INFO_ALL), *spells = window.ById(ID_INFO_SPELLS);
    H3DlgItem *button = window.Find(IsHealthButton);
    healthBar::Resolve(button ? reinterpret_cast<const void *>(Field<H3DlgButton_proc>(button, 0x68)) : nullptr);
    if (!all || (!button && !healthBar::Exists()))
    {
        WriteLog(button != nullptr, "-", false, false);
        return; // no health bar: the two old rows stay
    }

    const int left = all->GetX(), top = all->GetY();
    const int gap = spells && spells->GetY() > top ? spells->GetY() - top : 30;
    H3DlgItem *allText = RowText(window, all);
    Hide(all);
    Hide(spells);
    Hide(RowText(window, spells));

    // Both empty boxes covered: the row goes between them. Otherwise it takes the place of the first row.
    const bool covered = cover::Make(window, left - 3, top - 3, 38, gap + 31, COVER_SHIFT);
    const int rowY = covered ? top + gap / 2 : top; // the top of the 24 pixel high row

    LPCSTR boxDef = BoxDef(all);
    if (healthBar::Exists())
    {
        const int state = healthBar::IsOn() ? 1 : 0;
        healthBar::checkBox =
            H3DlgCustomButton::Create(left, rowY, ID_HEALTH, boxDef, healthBar::CheckBoxProc, state, state);
        if (healthBar::checkBox)
            window.dlg->AddItem(healthBar::checkBox);
    }
    WriteLog(button != nullptr, boxDef, healthBar::checkBox != nullptr, covered);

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
    int labelWidth = DrawnWidth(label);
    if (labelWidth <= 0)
        labelWidth = TextWidth(label);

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

// ------------------------------------------------------------------------------------------ the Default button
// The game's Default (0x46F3E4) gives every option item its new look: it looks each one up by its number (0x5FF5B0) and
// sends it a message (0x5FED80) without checking that it was found. BattleSpeed.era takes the three speed buttons away
// (230..232: it jumps over their making at 0x46E1F0) and puts ten of its own in; it changes that loop of Default too,
// but where that change is not in effect (seen in the Multiverse: the loop still starts at 230), Default ends the game
// on the first missing button. Each of these twelve calls now passes over an item that is not there.
constexpr DWORD DEFAULT_ITEM_CALLS[] = {0x46F405, 0x46F42E, 0x46F44E, 0x46F46E, 0x46F48D, 0x46F4AD,
                                        0x46F4CD, 0x46F4EC, 0x46F50C, 0x46F52C, 0x46F553, 0x46F57B};

int __stdcall DefaultItemMessage(HiHook *h, H3DlgItem *item, int command, int value)
{
    if (!item)
        return 0;
    return THISCALL_3(int, h->GetDefaultFunc(), item, command, value);
}

// ------------------------------------------------------------------------------------------ N: to the new game screen
// N on the adventure map (advManager::processKeyPress, 0x4092CC) asks the game's own question, puts 101 (PAGE_NEW_GAME)
// into the game menu target (0x697728) and closes the map: advManager::main (0x408710) answers its message with
// 0x4000/1, the manager loop ends and the main loop opens the game menu on that page (0x4EEF51). In a battle the map
// cannot do that: it waits in the middle of a move (or of the computer's turn) for startBattle (0x4AD160) to return.
//
// ERA 3.9.14 and later export FastQuitToGameMenu: an exception that ERA catches around every manager loop
// (Triggers.pas, Splice_ExecuteManager). Older ERA (the one of the Multiverse) has neither the export nor anything that
// catches such an exception, and an exception that nobody catches ends the game. So the plugin does it on its own:
// - the battle loop ends without a winner, as for the restart (BattleLoop); the battle screen closes normally;
// - at the point of startBattle where the battle screen is gone (0x4ADFE8), the plugin undoes what the rest of
//   startBattle and WoG's battle wrapper always undo, and goes straight back (longjmp) to its own hook of
//   advManager::main, which closes the map as N does. longjmp unwinds every frame between (the move or the computer's
//   turn, WoG, the replay plugin): their own clean-up runs, their code does not. So nothing of the battle's end happens:
//   no results, experience, deaths, loot or after-battle scripts, as when leaving from the map;
// - it is refused (with a message) while a script of ERA runs between the map and the battle (a battle started by a
//   script), because old ERA does not clean up its script state for such a jump.
bool IsMultiplayer()
{
    return IntAt(NETWORK_GAME) || IntAt(GAME_TYPE) == 3;
}

namespace quit
{
constexpr DWORD ADVENTURE_MAIN = 0x408710; // advManager::main: the manager loop gives it every message of the map
constexpr DWORD START_BATTLE = 0x4AD160;   // advManager::startBattle (10 arguments): every battle of the map
constexpr DWORD BATTLE_CLOSED = 0x4ADFE8;  // in it: the battle screen (call 0x4B09D0) has returned
constexpr DWORD MENU_TARGET = 0x697728;
constexpr int PAGE_NEW_GAME = 101;

jmp_buf back;            // in Catch, around advManager::main
bool catching = false;   // the outermost advManager::main runs inside Catch
DWORD catcherStack = 0;  // Catch's frame
int battles = 0;         // startBattle calls running inside it
DWORD battleStack = 0;   // the frame of the innermost one
bool armed = false;      // the battle closes for N: jump back at BATTLE_CLOSED

using FastQuitFunc = int(__stdcall *)(int);
FastQuitFunc EraFastQuit()
{
    static bool looked = false;
    static FastQuitFunc function = nullptr;
    if (!looked)
    {
        looked = true;
        if (const HMODULE era = GetModuleHandleA("era.dll"))
            function = reinterpret_cast<FastQuitFunc>(GetProcAddress(era, "FastQuitToGameMenu"));
    }
    return function;
}

// --- a script running between the map and the battle
// ERA runs every trigger inside a try block of its own code (in 3.9.11: the function with "OnTrigger "): while a script
// is running, an exception frame whose handler is ERA's code is registered. Its wrappers of the battle's way (startBattle
// in WoG, 0x75ADD9, and the meeting of heroes, 0x4A2470) register none. Only live frames are on that chain.
struct Range
{
    DWORD low, high;
};

const std::vector<Range> &ScriptCode() // the code sections of ERA (its script engine) and of the ERM hook plugin
{
    static std::vector<Range> ranges;
    static bool done = false;
    if (done)
        return ranges;
    done = true;
    for (LPCSTR name : {"era.dll", "erm_hooker.era"})
    {
        BYTE *base = reinterpret_cast<BYTE *>(GetModuleHandleA(name));
        if (!base)
            continue;
        const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
        const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
            if (section->Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE))
                ranges.push_back({reinterpret_cast<DWORD>(base) + section->VirtualAddress,
                                  reinterpret_cast<DWORD>(base) + section->VirtualAddress + section->Misc.VirtualSize});
    }
    return ranges;
}

DWORD ScriptFrame(const DWORD low, const DWORD high) // the handler of such a frame between low and high, or 0
{
    const std::vector<Range> &code = ScriptCode();
    DWORD at = __readfsdword(0);
    for (int count = 0; at && at != 0xFFFFFFFF && at < high && count < 10000; ++count)
    {
        if (!healthBar::Readable(reinterpret_cast<const void *>(at), 8))
            break;
        const DWORD *record = reinterpret_cast<const DWORD *>(at);
        if (at > low)
            for (const Range &range : code)
                if (record[1] >= range.low && record[1] < range.high)
                    return record[1];
        if (record[0] <= at) // the chain goes up the stack
            break;
        at = record[0];
    }
    return 0;
}

void LogRefusal(const DWORD handler)
{
    FILE *file = nullptr;
    if (fopen_s(&file, "Runtime\\mv_battle_options.log", "a") || !file)
        return;
    HMODULE module = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(handler), &module) && module)
        GetModuleFileNameA(module, path, MAX_PATH);
    fprintf(file, "N in battle refused: a script is running (exception handler %08X = %s + %X)\n",
            static_cast<unsigned>(handler), path, static_cast<unsigned>(handler - reinterpret_cast<DWORD>(module)));
    fclose(file);
}

bool CanLeave(const bool log = false)
{
    if (!catching || battles <= 0 || !battleStack || battleStack >= catcherStack)
        return false;
    const DWORD handler = ScriptFrame(battleStack, catcherStack);
    if (handler && log)
        LogRefusal(handler);
    return !handler;
}

bool Possible()
{
    return EraFastQuit() || CanLeave(true);
}

// --- the jump
// What the rest of startBattle does in any case (0x4ADFE8..0x4AE006 and 0x4AE58D..0x4AE632), what WoG's battle wrapper
// resets after it (0x75AEC2..0x75AEEA) and what ERA's own fast quit resets (NormalizeFastQuitState).
void UndoBattleState(const DWORD frame)
{
    const DWORD mouse = DwordAt(0x6992B0);
    if (mouse)
    {
        THISCALL_3(void, 0x50CEA0, mouse, 0, 1); // the adventure map's mouse pointer
        THISCALL_2(void, 0x50D7B0, mouse, 1);
    }
    IntAt(0x699598) = 0;                     // how much of the map the battle has put away
    IntAt(0x698A10) = IntAt(frame - 0x30);   // kept by startBattle before the battle
    IntAt(0x69CCF4) = IntAt(frame - 0x3C);   // the player whose turn it is, kept by startBattle
    if (ByteAt(frame + 0x28))                // a battle at a creature bank
    {
        ByteAt(0x6985F3) = 0;
        ByteAt(0x697794) = 0;
    }
    IntAt(0x699590) = 0;                     // a battle is going on
    THISCALL_1(void, 0x558190, 0x69D680);    // the game clock runs again

    IntAt(0x2860244) = 0;
    IntAt(0x2860248) = 0;
    IntAt(0x79F138) = 1;
    IntAt(0x2860234) = 0;
    IntAt(0x2861E14) = 0;

    if (BYTE *adventure = reinterpret_cast<BYTE *>(DwordAt(0x6992B8)))
    {
        Field<int>(adventure, 0x218) = -1; // the monster attack picture of the map
        Field<int>(adventure, 0x21C) = -1;
        Field<int>(adventure, 0x220) = 0;
    }
}

int __stdcall BattleClosed(LoHook *, HookContext *context)
{
    if (!armed)
        return EXEC_DEFAULT;
    armed = false;
    if (!catching) // cannot be: N was refused then
        return EXEC_DEFAULT;
    UndoBattleState(context->ebp);
    longjmp(back, 1);
    return NO_EXEC_DEFAULT; // not reached
}

int CloseMap(H3Msg *msg)
{
    ResetState();
    IntAt(MENU_TARGET) = PAGE_NEW_GAME;
    msg->command = static_cast<eMsgCommand>(0x4000);
    msg->subtype = static_cast<eMsgSubtype>(1);
    return 2;
}

// No C++ objects here: longjmp comes back into this frame.
__declspec(noinline) int Catch(HiHook *h, void *adventure, H3Msg *msg)
{
    catching = true;
    catcherStack = reinterpret_cast<DWORD>(&h);
    battles = 0;
    battleStack = 0;
    armed = false;
    int result;
    if (setjmp(back) == 0)
        result = THISCALL_2(int, h->GetDefaultFunc(), adventure, msg);
    else
        result = CloseMap(msg);
    catching = false;
    battles = 0;
    battleStack = 0;
    return result;
}

int __stdcall AdventureMain(HiHook *h, void *adventure, H3Msg *msg)
{
    if (catching && reinterpret_cast<DWORD>(&h) >= catcherStack) // Catch was left by an exception (ERA's fast quit)
        catching = false;
    if (catching || !adventure || !msg)
        return THISCALL_2(int, h->GetDefaultFunc(), adventure, msg);
    return Catch(h, adventure, msg);
}

int __stdcall StartBattle(HiHook *h, void *adventure, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8,
                          int a9, int a10)
{
    const DWORD outer = battleStack;
    ++battles;
    battleStack = reinterpret_cast<DWORD>(&h);
    const int result =
        THISCALL_11(int, h->GetDefaultFunc(), adventure, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10);
    --battles;
    battleStack = outer;
    return result;
}
} // namespace quit

bool IsNewGameKey(const H3Msg *msg)
{
    return msg->command == eMsgCommand::KEY_DOWN && static_cast<int>(msg->subtype) == static_cast<int>(eVKey::H3VK_N) &&
           !msg->IsAltPressed() && !msg->IsShiftPressed() && !IsMultiplayer();
}

// Ctrl+N does not ask, as on the map.
void NewGame(const H3Msg *msg)
{
    if (!quit::Possible())
        H3Messagebox::Show(optText::Get(optText::NEW_GAME_NOT_POSSIBLE));
    else if (msg->IsCtrlPressed() || H3Messagebox::Choice(P_GeneralText->GetText(NEW_GAME_QUESTION)))
        newGame = true; // done in BattleLoop, after this step of the battle
}

// Called after a step of the battle loop. ERA's fast quit does not come back if it works.
void QuitToNewGame()
{
    if (const quit::FastQuitFunc eraQuit = quit::EraFastQuit())
        eraQuit(quit::PAGE_NEW_GAME);
    if (quit::CanLeave())
    {
        quit::armed = true;
        leaving = true;
    }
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
// (combatManager::close, 0x462E40, frees everything). Then the replay plugin skips what follows a battle (0x4ADFE8) and
// opens the battle again, or, for N, the plugin jumps back to the map from there (quit::BattleClosed).
int __stdcall BattleLoop(HiHook *h, H3CombatManager *combat, H3Msg *msg)
{
    const int result = THISCALL_2(int, h->GetDefaultFunc(), combat, msg);
    if (newGame)
    {
        newGame = false;
        QuitToNewGame();
    }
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
    quit::armed = false;
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetState();
    quit::armed = false;
    UseFullUnitInfo();
}

} // namespace

void battleOptions::Install(PatcherInstance *pi)
{
    pi->WriteHiHook(OPTIONS_DO_MODAL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(OptionsWindow));
    pi->WriteHiHook(BATTLE_LOOP, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(BattleLoop));
    pi->WriteHiHook(PLAYER_MESSAGE, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(PlayerMessage));
    pi->WriteHiHook(MESSAGE_BOX, SPLICE_, EXTENDED_, FASTCALL_, reinterpret_cast<void *>(MessageBoxHook));
    for (const DWORD call : DEFAULT_ITEM_CALLS)
        pi->WriteHiHook(call, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(DefaultItemMessage));
    pi->WriteHiHook(quit::ADVENTURE_MAIN, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(quit::AdventureMain));
    pi->WriteHiHook(quit::START_BATTLE, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(quit::StartBattle));
    pi->WriteLoHook(quit::BATTLE_CLOSED, quit::BattleClosed);

    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnNewBattleOrGame, "OnAfterBattleUniversal");
    Era::RegisterHandler(OnNewBattleOrGame, "OnBattleReplay");
    Era::RegisterHandler(OnNewBattleOrGame, "OnGameEnter");
    Era::RegisterHandler(OnNewBattleOrGame, "OnGameLeave");
}
