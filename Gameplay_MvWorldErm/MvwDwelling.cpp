// Dwellings of the map: the picture in the "would you like to recruit" message, free or paid creatures of level 1, and
// recruiting in the dwellings of allies.
//
// How the game does it (homm3-decomp src/events.cpp doEventCreatureGenerator, src/ai_player.cpp):
//   * Every dwelling asks "would you like to recruit ...?" first (normalDialog with OK and Cancel).
//   * Creatures of level 1 then join for nothing, all that are there. All others open the recruit window.
//   * An ally's dwelling asks the same question, but then only shows the recruit window with all its buttons off, also
//     for level 1. It stays the ally's.
//   * Computer players: type_AI_creature_purchaser marks the level 1 creatures of a dwelling as free. They never go to
//     an ally's dwelling (philai.cpp valueOfGenerator), so nothing has to be changed there.
//
//   * HD mod skips the question of all dwellings but those of level 1. For that it puts a jump over the call of
//     normalDialog at 0x4A18FF, so nothing else can be hooked there. Its jump ends in normalDialog as well, and that is
//     where the question is caught here.
//
// Free (the game's way): the question is asked in a window of the same look with the battle picture of the creature,
// drawn like in the recruit window; right-clicking it opens the creature's information window.
// Paid (MVW_FreeLevel1Dwelling 0): as for all other levels. That is the game's question and then the recruit window, or
// with HD mod the recruit window at once.
// Allies (MVW_RecruitAllyDwelling 1): the dwelling counts as the visitor's own during the visit.
#include "MvwCore.h"
#include <algorithm>
#include <vector>

namespace mvw
{
namespace
{
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.Dwelling";
constexpr INT32 SAVE_VERSION = 2; // 1 had no recruitFromAllies
constexpr INT32 CREATURE_KINDS = 4; // a dwelling has up to 4 creatures

constexpr INT32 MESSAGE_OK_CANCEL = 2; // normalDialog's window type
constexpr INT32 ANSWER_YES = 0x7805;
constexpr INT32 ANSWER_NO = 0x7806;

// Both go into the saved game. The first values are the game's own rules.
bool freeLevel1 = true;         // MVW_FreeLevel1Dwelling
bool recruitFromAllies = false; // MVW_RecruitAllyDwelling

INT32 CreatureCount()
{
    return IntAt(0x4A1657); // WoG's number of creatures, the operand other plugins read it from
}

// 1..8, 0 = there is no such creature
INT32 LevelOf(INT32 creature)
{
    return creature >= 0 && creature < CreatureCount() ? P_CreatureInformation[creature].level + 1 : 0;
}

bool IsLevel1(INT32 creature)
{
    return LevelOf(creature) == 1;
}

std::vector<INT32> Level1Creatures(const H3Generator &dwelling)
{
    std::vector<INT32> found;
    for (INT32 i = 0; i < CREATURE_KINDS; ++i)
        if (IsLevel1(dwelling.creatureTypes[i]))
            found.push_back(dwelling.creatureTypes[i]);
    return found;
}

// The dwelling a human player's hero is visiting right now.
struct Visit
{
    H3Hero *hero = nullptr;
    H3Generator *dwelling = nullptr;
    INT32 ally = -1;      // the real owner while an ally's dwelling counts as the visitor's
    bool guarded = false; // at the start: then the first messages are about the guards
    bool asked = false;   // the question has come
} visit;

H3Generator *DwellingAt(H3Position position)
{
    H3Main *game = Game();
    if (!game || !game->dwellings.begin())
        return nullptr;
    for (H3Generator *it = game->dwellings.begin(); it != game->dwellings.end(); ++it)
        if (it->x == position.GetX() && it->y == position.GetY() && it->z == position.GetZ())
            return it;
    return nullptr;
}

// ------------------------------------------------------------------------------------------------
// The window
// ------------------------------------------------------------------------------------------------
constexpr INT32 PICTURE_WIDTH = 100; // the recruit window's
constexpr INT32 PICTURE_HEIGHT = 130;
constexpr INT32 PICTURE_GAP = 20;
constexpr INT32 PICTURE_ID = 100;    // + number of the picture; its backdrop and frame have the same id
constexpr INT32 PICTURE_GROUP = 2;   // standing
constexpr INT32 PICTURE_STYLE = 0x12; // battle animation, as in the recruit window
constexpr DWORD FRAME_TIME = 100;
constexpr INT32 TEXT_TOP = 30;
constexpr INT32 TEXT_MAX_HEIGHT = 300;
constexpr INT32 BUTTONS_HEIGHT = 62;

LPCSTR Backdrop(INT32 town)
{
    static const LPCSTR NAMES[] = {"CrBkgNeu.pcx", "CrBkgCas.pcx", "CrBkgRam.pcx", "CrBkgTow.pcx", "CrBkgInf.pcx",
                                   "CrBkgNec.pcx", "CrBkgDun.pcx", "CrBkgStr.pcx", "CrBkgFor.pcx", "CrBkgEle.pcx"};
    return town >= 0 && town <= 8 ? NAMES[town + 1] : NAMES[0];
}

// The information window of the recruit window's right click. 0x764AD6 is WoG's version of the constructor
// (0x5F45B0), the one ERA_HelpDialog uses too: it keeps the stack experience data right.
void ShowCreatureInfo(INT32 creature)
{
    const INT32 savedResult = P_WindowManager->resultItemID;
    H3CreatureInfoDlg *memory = H3ObjectAllocator<H3CreatureInfoDlg>().allocate(1);
    if (!memory)
        return;
    H3CreatureInfoDlg *dlg = THISCALL_5(H3CreatureInfoDlg *, 0x764AD6, memory, creature, 0, 0, 0); // no OK button
    if (dlg)
    {
        dlg->SetX((std::max)(0, (H3GameWidth::Get() - dlg->GetWidth()) / 2));
        dlg->SetY((std::max)(0, (H3GameHeight::Get() - dlg->GetHeight()) / 2));
        THISCALL_1(VOID, 0x5F4B90, dlg);       // shown while the right button is held
        THISCALL_2(INT32, 0x5F3EC0, dlg, TRUE); // destroys it and frees the memory
    }
    P_WindowManager->resultItemID = savedResult;
}

class RecruitQuestion : public H3Dlg
{
  public:
    struct Size
    {
        INT32 width, height, textHeight;
    };

    // Measured like the game's own message window (calculateNormalDialogSize), with room for the pictures.
    static Size Measure(LPCSTR text, INT32 pictures)
    {
        H3Font *font = P_MediumFont->Get();
        Size size;
        const INT32 row = pictures * PICTURE_WIDTH + (pictures - 1) * PICTURE_GAP;
        size.width = (std::max)(256, row + 60);
        size.width = (std::max)(size.width, INT32(font->GetMaxWordWidth(text)) + 50);
        size.width = (size.width + 63) & ~63;
        size.textHeight = font->GetLinesCountInText(text, size.width - 50) * font->height;
        size.height = TEXT_TOP + size.textHeight + PICTURE_GAP + PICTURE_HEIGHT + PICTURE_GAP + BUTTONS_HEIGHT;
        return size;
    }

    RecruitQuestion(LPCSTR text, const Size &size, const std::vector<INT32> &creatures)
        : H3Dlg(size.width, size.height), creatures(creatures), nextFrame(GetTime() + FRAME_TIME)
    {
        CreateText(25, TEXT_TOP, size.width - 50, size.textHeight, text, NH3Dlg::Text::MEDIUM, eTextColor::REGULAR, 1,
                   eTextAlignment::MIDDLE_CENTER);
        const INT32 count = INT32(creatures.size());
        INT32 x = (size.width - count * PICTURE_WIDTH - (count - 1) * PICTURE_GAP) / 2;
        const INT32 y = TEXT_TOP + size.textHeight + PICTURE_GAP;
        for (INT32 i = 0; i < count; ++i, x += PICTURE_WIDTH + PICTURE_GAP)
            AddPicture(x, y, PICTURE_ID + i, creatures[i]);
        const INT32 buttons = size.height - BUTTONS_HEIGHT + 1; // places of the game's message window
        CreateOKButton(size.width / 2 - 73, buttons);           // Enter
        CreateCancelButton(size.width / 2 + 9, buttons);        // Esc
    }

    bool accepted = false;

  protected:
    void OnOK() override { accepted = true; }

    BOOL OnRightClick(H3DlgItem *item) override
    {
        const INT32 picture = item->GetID() - PICTURE_ID;
        if (picture < 0 || picture >= INT32(creatures.size()))
            return TRUE;
        ShowCreatureInfo(creatures[picture]);
        nextFrame = GetTime() + FRAME_TIME;
        return FALSE;
    }

    BOOL DialogProc(H3Msg &) override
    {
        const DWORD now = GetTime();
        if (INT32(now - nextFrame) >= 0)
        {
            nextFrame = now + FRAME_TIME;
            for (H3DlgDef *sprite : sprites)
                THISCALL_1(VOID, 0x4EB140, sprite); // next frame of a random movement, as in the recruit window
            if (!sprites.empty())
                Redraw();
        }
        return TRUE;
    }

  private:
    void AddPicture(INT32 x, INT32 y, INT32 id, INT32 creature)
    {
        const H3CreatureInformation &info = P_CreatureInformation[creature];
        CreatePcx(x, y, PICTURE_WIDTH, PICTURE_HEIGHT, id, Backdrop(info.town));
        H3DlgDef *sprite = H3ObjectAllocator<H3DlgDef>().allocate(1);
        if (sprite)
        {
            THISCALL_12(H3DlgDef *, 0x4EA800, sprite, x, y, PICTURE_WIDTH, PICTURE_HEIGHT, id, info.defName, 0,
                        PICTURE_GROUP, 0, 0, PICTURE_STYLE);
            AddItem(sprite);
            if (sprite->GetDef())
                sprites.push_back(sprite);
        }
        if (H3DlgFrame *frame = H3DlgFrame::Create(x - 1, y - 1, PICTURE_WIDTH + 2, PICTURE_HEIGHT + 2, id,
                                                   H3RGB565::Highlight()))
            AddItem(frame);
    }

    std::vector<INT32> creatures;
    std::vector<H3DlgDef *> sprites;
    DWORD nextFrame;
};

// ERM's !!OB:M turns the messages of an object off. WoG checks it at the start of normalDialog (0x4F6C0A calls
// Check4MessageEnable), so the game's own window has to be asked then. The address of WoG's variable M_MDisabled stands
// in the part of that function which is written in assembler, so its bytes do not depend on the compiler:
//     mov eax,[M_MDisabledNext]; mov [M_MDisabled],eax; popa
// Returns 0 if it is not there.
UINT MessageSwitch()
{
    constexpr UINT CHECK_CALL = 0x4F6C0A;
    constexpr UINT SEARCH = 0x60;
    if (ByteAt(CHECK_CALL) != 0xE8)
        return 0;
    UINT check = CHECK_CALL + 5 + UINT(IntAt(CHECK_CALL + 1));
    if (ByteAt(check) == 0xE9)
        check += 5 + UINT(IntAt(check + 1));
    for (UINT at = check; at < check + SEARCH; ++at)
        if (ByteAt(at) == 0xA1 && ByteAt(at + 5) == 0xA3 && (ByteAt(at + 10) == 0x61 || ByteAt(at + 10) == 0x66))
            return UINT(IntAt(at + 6));
    return 0;
}

bool MessagesTurnedOff()
{
    const UINT variable = MessageSwitch();
    return variable && IntAt(variable) != 0;
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------
bool Guarded(const H3Generator &dwelling)
{
    for (INT32 i = 0; i < 7; ++i)
        if (dwelling.defenders.type[i] >= 0 && dwelling.defenders.count[i] > 0)
            return true;
    return false;
}

INT32 ActivePlayer()
{
    return IntAt(0x69CCF4);
}

// The dwelling of another player in the visitor's team (game::onSameTeam).
bool IsAllys(const H3Generator &dwelling)
{
    const INT32 owner = dwelling.ownerID;
    const INT32 player = ActivePlayer();
    if (owner < 0 || owner > 7 || player < 0 || player > 7 || owner == player)
        return false;
    return Game()->mapInfo.playerTeam[owner] == Game()->mapInfo.playerTeam[player];
}

// HD mod's jump over the call of the question, see above.
bool QuestionsSkipped()
{
    return ByteAt(0x4A18FF) != 0xE8;
}

void __stdcall Dwelling_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                              INT32 human)
{
    const Visit outer = visit;
    visit = Visit();
    if (human & 0xFF) // a bool on the stack
    {
        visit.hero = hero;
        visit.dwelling = DwellingAt(H3Position(position));
        if (visit.dwelling)
        {
            visit.guarded = Guarded(*visit.dwelling);
            if (recruitFromAllies && IsAllys(*visit.dwelling))
            {
                // Given back below. No map is drawn until then, so its flag keeps the colour.
                visit.ally = visit.dwelling->ownerID;
                visit.dwelling->ownerID = INT8(ActivePlayer());
            }
        }
        else
            Log("Dwelling question: the dwelling was not found");
    }
    THISCALL_5(VOID, hook->GetDefaultFunc(), manager, hero, cell, position, human);
    if (visit.ally >= 0)
        if (H3Generator *dwelling = DwellingAt(H3Position(position)))
            dwelling->ownerID = INT8(visit.ally);
    visit = outer;
}

// doEventCreatureGenerator has three messages: fight the guards?, recruit?, and what has joined. Only the first two have
// OK and Cancel. The second one is written in the game's common buffer.
bool IsRecruitQuestion(LPCSTR text, INT32 type, INT32 picture)
{
    if (!visit.dwelling || !visit.hero || visit.asked || type != MESSAGE_OK_CANCEL || picture != -1)
        return false;
    return !visit.guarded || (text == reinterpret_cast<LPCSTR>(adr::TEXT_BUFFER) && !Guarded(*visit.dwelling));
}

// normalDialog, every message window of the game
void __stdcall Message_Window(HiHook *hook, LPCSTR text, INT32 type, INT32 x, INT32 y, INT32 picture1, INT32 sub1,
                              INT32 picture2, INT32 sub2, INT32 special, INT32 timeout, INT32 picture3, INT32 sub3)
{
    if (!IsRecruitQuestion(text, type, picture1))
    {
        FASTCALL_12(VOID, hook->GetDefaultFunc(), text, type, x, y, picture1, sub1, picture2, sub2, special, timeout,
                    picture3, sub3);
        return;
    }
    visit.asked = true;
    H3Generator &dwelling = *visit.dwelling;
    H3Hero *const hero = visit.hero;
    const std::vector<INT32> creatures = Level1Creatures(dwelling);
    const bool paid = !freeLevel1 && !creatures.empty();

    bool asked = false;
    LPCSTR reason = nullptr; // why the game's own window comes
    if (creatures.empty())
        reason = "it has no creatures of level 1";
    else if (MessagesTurnedOff())
        reason = "messages are turned off (!!OB:M)";
    else if (paid && QuestionsSkipped())
    {
        P_WindowManager->resultItemID = ANSWER_YES; // like HD mod for the other levels
        asked = true;
    }
    else if (paid)
        reason = "level 1 is paid (MVW_FreeLevel1Dwelling is 0)";
    else if (IntAt(0x69959C)) // the game's window also listens to the network
        reason = "network game";
    else
    {
        const std::string copy = text; // the text lies in the game's common buffer
        const RecruitQuestion::Size size = RecruitQuestion::Measure(copy.c_str(), INT32(creatures.size()));
        if (size.textHeight <= TEXT_MAX_HEIGHT)
        {
            bool accepted = false;
            {
                RecruitQuestion question(copy.c_str(), size, creatures);
                question.Start();
                accepted = question.accepted;
            } // the window is gone before its answer is stored
            P_WindowManager->resultItemID = accepted ? ANSWER_YES : ANSWER_NO;
            asked = true;
        }
        else
            reason = "the text is too long";
    }
    static INT32 logged = 0; // enough to see what happens, without filling the disk
    if (++logged <= 200)
        Log("Dwelling type %d at %d/%d/%d, creature %d (level %d): %s", dwelling.subtype, dwelling.x, dwelling.y,
            dwelling.z, dwelling.creatureTypes[0], LevelOf(dwelling.creatureTypes[0]),
            !asked  ? reason
            : paid  ? "recruit window at once"
                    : "picture window");
    if (!asked)
        FASTCALL_12(VOID, hook->GetDefaultFunc(), text, type, x, y, picture1, sub1, picture2, sub2, special, timeout,
                    picture3, sub3);

    // Paid: straight to the recruit window with everything the dwelling has. "No" then ends the visit before the game
    // gives the level 1 creatures away. In an ally's dwelling the game itself shows the recruit window, with its
    // buttons off.
    if (paid && P_WindowManager->resultItemID != ANSWER_NO && dwelling.ownerID == ActivePlayer())
    {
        H3RecruitMgr recruit(hero->army, dwelling);
        recruit.Run();
        P_WindowManager->resultItemID = ANSWER_NO;
    }
}

// type_AI_creature_purchaser(player, dwelling): the list of what a computer player can get in a dwelling. Used both for
// deciding where to go and for taking the creatures.
struct AIPurchaser
{
    struct Source
    {
        INT32 type;
        INT16 *amount;
        INT16 number;
        BOOL8 free;
    };
    h3unk8 _f_00[0x30];
    Source *first; // [30]
    Source *last;  // [34]
    Source *end;   // [38]
};
static_assert(sizeof(AIPurchaser) == 0x3C && sizeof(AIPurchaser::Source) == 12, "type_AI_creature_purchaser");

AIPurchaser *__stdcall AI_DwellingOffer(HiHook *hook, AIPurchaser *purchaser, INT32 player, H3Generator *dwelling)
{
    AIPurchaser *result = THISCALL_3(AIPurchaser *, hook->GetDefaultFunc(), purchaser, player, dwelling);
    if (!freeLevel1)
        for (AIPurchaser::Source *source = purchaser->first; source != purchaser->last; ++source)
            source->free = FALSE;
    return result;
}

const Signature SIGNATURES[] = {
    {HOOK_DWELLING,
     "dwelling",
     fn::DWELLING_VISIT,
     {{0x7E, adr::MAIN}, {0x13F, adr::CREATURES}, {0x3DB, adr::TEXT_BUFFER}},
     {}},
    // push ebp; mov ebp,esp; push -1; push (handler)
    {HOOK_DWELLING, "dwelling", fn::MESSAGE_WINDOW, {{0, 0x6AEC8B55}, {2, 0x68FF6AEC}}, {}},
    {HOOK_AI_DWELLING, "ai_dwelling", fn::AI_DWELLING_OFFER, {{0x79, adr::CREATURES}}, {}},
};

// ------------------------------------------------------------------------------------------------
// ERM function and events
// ------------------------------------------------------------------------------------------------

// One function sets and asks: P0 or P1 sets, P?(variable) asks.
void Switch(LPCSTR name, bool &value, bool original)
{
    const INT32 wanted = Era::x[1];
    if (IsQuestion(1))
    {
        Era::x[1] = value ? 1 : 0;
        return;
    }
    if (wanted != 0 && wanted != 1)
    {
        ShowError(name, "zero_one", "the value must be 1 or 0");
        return;
    }
    if ((wanted != 0) != original && !(hookBits & HOOK_DWELLING))
    {
        ShowError(name, "hook", "this part is not connected to the game, see MvWorldErm.log");
        return;
    }
    value = wanted != 0;
}

// !!FU(MVW_FreeLevel1Dwelling):P(1 = free, as in the game / 0 = paid);
void __stdcall OnFreeLevel1Dwelling(Era::TEvent *)
{
    Switch("MVW_FreeLevel1Dwelling", freeLevel1, true);
}

// !!FU(MVW_RecruitAllyDwelling):P(1 = allies may recruit / 0 = they may only look, as in the game);
void __stdcall OnRecruitAllyDwelling(Era::TEvent *)
{
    Switch("MVW_RecruitAllyDwelling", recruitFromAllies, false);
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    INT32 data[3] = {SAVE_VERSION, freeLevel1 ? 1 : 0, recruitFromAllies ? 1 : 0};
    Era::WriteSavegameSection(sizeof(data), data, SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    ResetDwelling();
    INT32 data[3] = {};
    const INT32 size = Era::ReadSavegameSection(sizeof(data), data, SAVE_SECTION);
    if (size < INT32(2 * sizeof(INT32)) || data[0] < 1 || data[0] > SAVE_VERSION)
        return;
    freeLevel1 = data[1] != 0;
    recruitFromAllies = size == sizeof(data) && data[2] != 0;
}
} // namespace

void ResetDwelling()
{
    freeLevel1 = true;
    recruitFromAllies = false;
    visit = Visit();
}

void InstallDwellingHooks(PatcherInstance *pi)
{
    Log("Dwellings:");
    if (InstallHook(pi, SIGNATURES[0], THISCALL_, reinterpret_cast<void *>(Dwelling_Visit)) &&
        !InstallHook(pi, SIGNATURES[1], FASTCALL_, reinterpret_cast<void *>(Message_Window)))
        hookBits &= ~HOOK_DWELLING; // only together
    InstallHook(pi, SIGNATURES[2], THISCALL_, reinterpret_cast<void *>(AI_DwellingOffer));
    Log("    creatures: %d, message switch of WoG: 0x%X, question at 0x4A18FF: %s", CreatureCount(), MessageSwitch(),
        QuestionsSkipped() ? "changed by another mod (HD mod skips it for levels 2 to 7)" : "the game's own");
}

void RegisterDwelling()
{
    Era::RegisterHandler(OnFreeLevel1Dwelling, "MVW_FreeLevel1Dwelling");
    Era::RegisterHandler(OnRecruitAllyDwelling, "MVW_RecruitAllyDwelling");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
