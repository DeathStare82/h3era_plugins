#include "pch.h"
#include "MonPreview.h"
#include "MvText.h"
#include "PluginSettings.h"
#include "CreatureSpellEffects.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace h3;
using namespace creatureInfo;

namespace preview
{
namespace
{
constexpr int PANEL_HEIGHT_ADD = 86;
constexpr int PANEL_Y_CORRECTION = 13;
constexpr int EXPANDED_PANEL_TYPE = 1;
constexpr int NATIVE_PANEL_HEIGHT = 288;
constexpr int BACKGROUND_SOURCE_Y = 70;
constexpr int COMBAT_SIDE_COUNT = 2;
constexpr int UNLIMITED_RETALIATIONS = 100; // 이만큼부터는 무제한으로 본다 (유닛 정보창과 같음)
constexpr DWORD PANEL_CTOR_FUNCTION = 0x46CA00;
constexpr DWORD PANEL_PREPARE_FUNCTION = 0x46D780;
constexpr DWORD PANEL_DTOR_FUNCTION = 0x46D710;
constexpr DWORD PANEL_REDRAW_FUNCTION = 0x5AA800;
constexpr DWORD PANEL_ADD_ITEM_FUNCTION = 0x5AA7B0;

// 글의 자리. 테두리는 배경 그림에 있다: 131~154 두 줄, 160~207 네 줄, 217~240 두 줄, 253~368 마법 목록
constexpr int LINE_HEIGHT = 12;
constexpr int TEXT_X = 9;
constexpr int TEXT_WIDTH = 60;
constexpr int MORALE_LUCK_Y = 217;
constexpr int ROW_Y[BATTLE_PREVIEW_ROWS] = {131, 143, 160, 172, 184, 196, 217, 229};

constexpr int SPELL_TITLE_Y = 254;
constexpr int SPELL_X = 7;
constexpr int SPELL_WIDTH = 64;
constexpr int SPELL_Y = 268;

// 원래 배너의 마법 그림 세 칸 (0x46CA00: x 15, y 169/207/245, 48x36). 넓힌 배너에서는 그 자리에 우리 글이 있다.
constexpr int NATIVE_SPELL_AREA_X = 15;
constexpr int NATIVE_SPELL_AREA_Y = 169;
constexpr int NATIVE_SPELL_AREA_WIDTH = 48;
constexpr int NATIVE_SPELL_AREA_HEIGHT = 245 + 36 - 169;
constexpr int NATIVE_FIRST_ITEM_ID = 2200; // 원래 배너의 항목 번호 2200~2218 (0x898~0x8AA)
constexpr int NATIVE_LAST_ITEM_ID = 2218;
constexpr DWORD TEXT_VTABLE = 0x642DC0;
constexpr int PANEL_PARENT_OFFSET = 0x24; // H3DlgBasePanel::parent
constexpr const char *OVERLAY_LOG = "Runtime\\mv_stackinfo_banner.log";

constexpr const char *GOOD_COLOR = "LightGreen";
constexpr const char *BAD_COLOR = "Orange";

class PanelItemDrawOrder : public H3DlgItem
{
  public:
    static int GetDrawOrder(const H3DlgItem *item) { return item->*(&PanelItemDrawOrder::zOrder); }
};

void AddPanelBackground(H3CombatMonsterPanel *panel, H3DlgPcx *background)
{
    auto &items = panel->GetItems();
    if (items.IsEmpty())
    {
        panel->AddItem(background);
        return;
    }
    // Match the native backdrop's drawing layer. The parent dialog and the
    // panel both draw this copy before the relocated native morale/luck items.
    const int order = PanelItemDrawOrder::GetDrawOrder(items[0]);
    if (!items.Insert(items.begin() + 1, background))
    {
        background->Destroy();
        return;
    }
    background->HideDeactivate();
    THISCALL_3(H3DlgItem *, PANEL_ADD_ITEM_FUNCTION, panel, background, order);
}

H3DlgText *AddText(H3CombatMonsterPanel *panel, int x, int y, int width, const char *text, int id, eTextAlignment align)
{
    H3DlgText *item = H3DlgText::Create(x, y, width, LINE_HEIGHT, text, NH3Dlg::Text::TINY, eTextColor::WHITE, id, align);
    if (item)
        panel->AddItem(item);
    return item;
}

void SetText(H3DlgText *item, const char *text)
{
    if (item)
        item->SetText(text);
}

void SetNumber(H3DlgText *item, int value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%d", value);
    SetText(item, buffer);
}

std::string Coloured(const std::string &text, const char *color)
{
    return std::string("{~") + color + "}" + text + "{~}";
}

// 사기·행운: +5 (초록), 0 (흰색), -2 (주황)
void SetSigned(H3DlgText *item, int value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), value > 0 ? "+%d" : "%d", value);
    SetText(item, value ? Coloured(buffer, value > 0 ? GOOD_COLOR : BAD_COLOR).c_str() : buffer);
}

const char *StateText(H3CombatCreature *stack)
{
    if (stack->IsWaiting())
        return mvText::Get(mvText::WAITING);
    if (stack->IsDefending())
        return mvText::Get(mvText::DEFENDING);
    return mvText::Get(stack->IsDone() ? mvText::DONE : mvText::BEFORE);
}

int GetCurrentUnitHealth(const H3CombatCreature *stack)
{
    return stack->numberAlive > 0 ? std::max(0, stack->info.hitPoints - stack->healthLost) : 0;
}

// 칸에 들어가도록 뒤를 자른다. 한글 한 글자(2바이트)의 가운데에서는 자르지 않는다.
std::string FitText(const std::string &text, int width)
{
    H3FontLoader font(NH3Dlg::Text::TINY);
    if (!font.Get() || font->GetMaxLineWidth(text.c_str()) <= width)
        return text;
    std::string fitted;
    for (size_t i = 0; i < text.size();)
    {
        const size_t bytes = static_cast<unsigned char>(text[i]) > 0x80 && i + 1 < text.size() ? 2 : 1;
        const std::string longer = fitted + text.substr(i, bytes);
        if (font->GetMaxLineWidth(longer.c_str()) > width)
            break;
        fitted = longer;
        i += bytes;
    }
    return fitted;
}

// 마법 이름. json 의 mv_stackinfo.banner.spell_names.<번호> 가 있으면 그것을 쓴다
// (이름을 줄이고 싶을 때, 또는 모드에서 그 칸을 다른 효과에 쓸 때).
std::string SpellName(int spellId)
{
    const std::string key = "mv_stackinfo.banner.spell_names." + std::to_string(spellId);
    const char *custom = Era::tr(key.c_str());
    if (custom && *custom && key != custom)
        return custom;
    const char *name = H3Spell::Get()[spellId].name;
    return name ? name : "";
}

int ResolvePanelColor(H3CombatCreature *stack, H3Hero *hero)
{
    if (hero && hero->owner >= 0 && hero->owner < limits::PLAYERS)
        return hero->owner;

    if (stack && stack->side >= 0 && stack->side < COMBAT_SIDE_COUNT && P_CombatManager)
    {
        const int player = P_CombatManager->heroOwner[stack->side];
        if (player >= 0 && player < limits::PLAYERS)
            return player;
    }

    if (P_Game)
    {
        const int player = P_Game->GetPlayerID();
        if (player >= 0 && player < limits::PLAYERS)
            return player;
    }
    return -1;
}

// 원래 배너 또는 이 플러그인이 만든 항목인가
bool IsKnownItem(int id)
{
    return (id >= NATIVE_FIRST_ITEM_ID && id <= NATIVE_LAST_ITEM_ID) ||
           (id >= ROW_FIRST_ITEM_ID && id < ROW_FIRST_ITEM_ID + static_cast<int>(BATTLE_PREVIEW_ROWS) * 2) ||
           id == EXTENSION_BG_ID || id == SPELL_TITLE_ID ||
           (id >= SPELL_FIRST_ITEM_ID && id < SPELL_FIRST_ITEM_ID + BATTLE_PREVIEW_SPELL_ROWS * 2);
}

// 항목이 원래 마법 그림 자리에 걸치는가 (whole: 그 안에 다 들어가는가)
bool OverNativeSpells(const H3DlgBasePanel *panel, H3DlgItem *item, bool whole)
{
    const int x = item->GetX() - panel->GetX();
    const int y = item->GetY() - panel->GetY();
    const int right = NATIVE_SPELL_AREA_X + NATIVE_SPELL_AREA_WIDTH;
    const int bottom = NATIVE_SPELL_AREA_Y + NATIVE_SPELL_AREA_HEIGHT;
    if (whole)
        return x >= NATIVE_SPELL_AREA_X && x + item->GetWidth() <= right && y >= NATIVE_SPELL_AREA_Y &&
               y + item->GetHeight() <= bottom;
    return x < right && x + item->GetWidth() > NATIVE_SPELL_AREA_X && y < bottom && y + item->GetHeight() > NATIVE_SPELL_AREA_Y;
}

// 숨긴 항목을 처음 숨길 때 한 번 적는다 (그 전에는 "없음"). 그래도 글이 보이면 이 파일로 다음 원인을 찾는다.
void LogOverlays(const H3DlgBasePanel *panel, const std::vector<H3DlgItem *> &hidden)
{
    static int written = 0; // 1: "없음"을 적었다, 2: 숨긴 항목을 적었다
    if (written == 2 || (hidden.empty() && written))
        return;
    written = hidden.empty() ? 1 : 2;
    FILE *file = nullptr;
    if (fopen_s(&file, OVERLAY_LOG, "w") || !file)
        return;
    std::fprintf(file, "Combat_MVStackInfoDlg: items of other plugins over the old spell pictures of the battle banner\n");
    if (hidden.empty())
        std::fprintf(file, "none found\n");
    for (H3DlgItem *item : hidden)
    {
        const DWORD vtable = *reinterpret_cast<DWORD *>(item);
        char path[MAX_PATH] = "game";
        HMODULE module = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(vtable), &module) && module && module != GetModuleHandleA(nullptr))
            GetModuleFileNameA(module, path, MAX_PATH);
        std::fprintf(file, "hidden: id %d at %d,%d size %dx%d, type %08X (%s)", item->GetID(),
                     item->GetX() - panel->GetX(), item->GetY() - panel->GetY(), item->GetWidth(), item->GetHeight(),
                     static_cast<unsigned>(vtable), path);
        if (vtable == TEXT_VTABLE)
            std::fprintf(file, ", text \"%s\"", item->Cast<H3DlgText>()->GetH3String().String());
        std::fprintf(file, "\n");
    }
    fclose(file);
}

// 다른 플러그인이 원래 마법 그림 위에 얹은 항목(예: 남은 턴 "x4")을 숨긴다. 배너에 넣은 것도, 배너를 가진
// 전투 화면에 바로 넣은 것도 찾는다 (화면 쪽은 그 자리 안에 다 들어가는 것만).
void HideOverlays(H3DlgBasePanel *panel)
{
    std::vector<H3DlgItem *> hidden;
    const auto hide = [&hidden](H3DlgItem *item) {
        item->HideDeactivate();
        if (std::find(hidden.begin(), hidden.end(), item) == hidden.end())
            hidden.push_back(item);
    };
    for (H3DlgItem *item : panel->GetItems())
        if (item && !IsKnownItem(item->GetID()) && OverNativeSpells(panel, item, false))
            hide(item);
    if (H3BaseDlg *parent = *reinterpret_cast<H3BaseDlg **>(reinterpret_cast<BYTE *>(panel) + PANEL_PARENT_OFFSET))
        for (H3DlgItem *item : parent->GetList())
            if (item && !IsKnownItem(item->GetID()) && OverNativeSpells(panel, item, true))
                hide(item);
    LogOverlays(panel, hidden);
}

std::string AssocStr(const std::string &name)
{
    const char *value = Era::GetAssocVarStrValue(name.c_str()); // Era가 새로 할당해서 돌려준다 → MemFree
    std::string out = value ? value : "";
    if (value)
        Era::MemFree(value);
    return out;
}

constexpr int STACKS_PER_SIDE = 21;
constexpr int MAX_ERM_SPELL_ROWS = 100;
} // namespace

// 적용된 마법 목록: 유닛 정보창(우클릭, ERM CM4)과 같은 ERM 함수 FU(Mv_AppliedSpellList)로 만든다
// (The Multiverse - 10. Hint.erm). x1 = 부대 번호(0~41), x2 = 1(배너용)로 부르면 함수가 남겨 둔다:
//   SN:W^Mv_BnSp_Count^             줄 수
//   SN:W^Mv_BnSp_<n>_Name^           마법 이름
//   SN:W^Mv_BnSp_<n>_Color^          글자색 코드 ({~LightGreen} 이로움 / {~Pink} 해로움 / {~White})
//   SN:W^Mv_BnSp_<n>_Turns^          남은 턴 (숫자, 또는 ∞)
// 함수 번호는 ERM이 i^Mv_AppliedSpellList_Func^ 에 넣어 둔다 (ERA 3.9 이후는 함수 이름의 변수에도 있다).
bool ErmSpellRows(const H3CombatCreature *stack, std::vector<BannerSpellRow> &rows)
{
    rows.clear();
    if (!stack || !Era::GetArgXVars || !Era::FireErmEvent || !Era::GetAssocVarIntValue || !Era::SetAssocVarIntValue)
        return false;
    int function = Era::GetAssocVarIntValue("Mv_AppliedSpellList_Func");
    if (function <= 0)
        function = Era::GetAssocVarIntValue("Mv_AppliedSpellList");
    Era::TXVars *args = Era::GetArgXVars();
    if (function <= 0 || !args)
        return false;

    Era::TXVars saved;
    std::memcpy(saved, *args, sizeof(saved));
    std::memset(*args, 0, sizeof(saved));
    (*args)[0] = stack->side * STACKS_PER_SIDE + stack->sideIndex;
    (*args)[1] = 1;
    Era::SetAssocVarIntValue("Mv_BnSp_Count", -1); // 함수가 돌지 않았으면 -1 그대로
    Era::FireErmEvent(function);
    std::memcpy(*args, saved, sizeof(saved));

    const int count = Era::GetAssocVarIntValue("Mv_BnSp_Count");
    if (count < 0)
        return false;
    for (int n = 1; n <= count && n <= MAX_ERM_SPELL_ROWS; ++n)
    {
        const std::string base = "Mv_BnSp_" + std::to_string(n) + "_";
        rows.push_back({AssocStr(base + "Name"), AssocStr(base + "Color"), AssocStr(base + "Turns")});
    }
    return true;
}

MonPreview::PanelItems MonPreview::CollectPanelItems(H3CombatMonsterPanel *panel)
{
    PanelItems result;
    result.panel = panel;
    if (!panel)
        return result;

    // 4000번부터 시작하는 "이름, 값, 이름, 값, ..." 번호를 줄로 되돌린다
    const auto setPair = [](TextPair &pair, int offset, H3DlgItem *item) {
        (offset & 1 ? pair.value : pair.name) = item->Cast<H3DlgText>();
    };
    for (H3DlgItem *item : panel->GetItems())
    {
        if (!item)
            continue;

        const int id = item->GetID();
        if (id == EXTENSION_BG_ID)
            result.background = item->Cast<H3DlgPcx>();
        else if (id == SPELL_TITLE_ID)
            result.spellTitle = item->Cast<H3DlgText>();
        else if (id == NATIVE_MORALE_ICON_ID)
            result.moraleLuckIcons[0] = item;
        else if (id == NATIVE_LUCK_ICON_ID)
            result.moraleLuckIcons[1] = item;
        else if (id >= NATIVE_SPELL_FIRST_ID && id <= NATIVE_SPELL_LAST_ID)
            result.nativeSpellItems[id - NATIVE_SPELL_FIRST_ID] = item;
        else if (id >= ROW_FIRST_ITEM_ID && id < ROW_FIRST_ITEM_ID + static_cast<int>(BATTLE_PREVIEW_ROWS) * 2)
            setPair(result.rows[(id - ROW_FIRST_ITEM_ID) / 2], id - ROW_FIRST_ITEM_ID, item);
        else if (id >= SPELL_FIRST_ITEM_ID && id < SPELL_FIRST_ITEM_ID + BATTLE_PREVIEW_SPELL_ROWS * 2)
            setPair(result.spells[(id - SPELL_FIRST_ITEM_ID) / 2], id - SPELL_FIRST_ITEM_ID, item);
    }

    return result;
}

MonPreview *MonPreview::instance = nullptr;

MonPreview &MonPreview::Get()
{
    if (!instance)
        instance = new MonPreview();
    return *instance;
}

MonPreview::MonPreview() : IGamePatch(globalPatcher->CreateInstance("EraPlugin.ExtendedMonPreviewPanel.daemon_n"))
{
    CreatePatches();
}

void MonPreview::CreatePatches()
{
    if (m_isInited)
        return;

    _pi->WriteHiHook(PANEL_CTOR_FUNCTION, THISCALL_, H3CombatMonsterPanel_Ctor);
    _pi->WriteHiHook(PANEL_PREPARE_FUNCTION, THISCALL_, H3CombatMonsterPanel_Prepare);
    _pi->WriteHiHook(PANEL_DTOR_FUNCTION, THISCALL_, H3CombatMonsterPanel_Dtor);
    _pi->WriteHiHook(PANEL_REDRAW_FUNCTION, THISCALL_, H3DlgBasePanel_Redraw);

    // Combat_BattleReplay wraps WoG's StartBattle call at 0x75AEB0; WoG fires
    // BA53 in 0x75ABB6 after that entire replay loop returns. Keep the cache
    // across panel destruction/recreation and allocate only for a real panel.
    Era::RegisterHandler(OnBattleFinishedOrGameLeave, "OnAfterBattleUniversal");
    Era::RegisterHandler(OnBattleFinishedOrGameLeave, "OnBeforeFastQuitToGameMenu");
    Era::RegisterHandler(OnBattleFinishedOrGameLeave, "OnGameLeave");
    Era::RegisterHandler(OnBattleFinishedOrGameLeave, "OnBeforeLoadGame");

    m_isInited = true;
}

void __stdcall MonPreview::OnBattleFinishedOrGameLeave(Era::TEvent *event)
{
    Get().ClearBattleResources();
}

void MonPreview::ClearBattleResources()
{
    // Never dereference cached widget pointers here: an interrupted game can
    // already have destroyed their dialogs. Live widgets keep their own refs
    // until their native destructors run, even if the cache is released first.
    activePanels.clear();
    if (extensionBackground)
    {
        extensionBackground->Dereference();
        extensionBackground = nullptr;
    }
}

MonPreview::PanelItems *MonPreview::FindPanelItems(H3DlgBasePanel *panel)
{
    for (auto &items : activePanels)
        if (items.panel == panel)
            return &items;
    return nullptr;
}

void MonPreview::RegisterPanel(H3CombatMonsterPanel *panel)
{
    if (!panel)
        return;
    if (auto *items = FindPanelItems(panel))
        *items = CollectPanelItems(panel);
    else
        activePanels.push_back(CollectPanelItems(panel));
}

void MonPreview::UnregisterPanel(H3CombatMonsterPanel *panel)
{
    for (auto it = activePanels.begin(); it != activePanels.end(); ++it)
        if (it->panel == panel)
        {
            activePanels.erase(it);
            return;
        }
}
void MonPreview::CreatePanelBackground()
{
    H3PcxLoader original("CCrPop.pcx");
    if (!original.Get() || original->width <= 0 || original->height <= BACKGROUND_SOURCE_Y)
        return;

    const int sourceY = BACKGROUND_SOURCE_Y;
    extensionBackground = H3LoadedPcx::Create(h3_NullString, original->width, original->height - sourceY);
    if (extensionBackground)
        original->DrawToPcx(0, sourceY, original->width, original->height - sourceY,
                            extensionBackground, 0, 0, TRUE);
}

H3CombatMonsterPanel *__stdcall MonPreview::H3CombatMonsterPanel_Ctor(HiHook *hook, H3CombatMonsterPanel *panel, int x,
                                                                      int y, int width, int height, H3BaseDlg *parent,
                                                                      DWORD type)
{
    const bool enabled = creatureInfo::GetPluginSettings().showExpandedBattleMonsterPanel;
    if (type == EXPANDED_PANEL_TYPE && enabled)
    {
        height += PANEL_HEIGHT_ADD;
        y = std::max(0, y - PANEL_HEIGHT_ADD + PANEL_Y_CORRECTION);
    }

    H3CombatMonsterPanel *result = THISCALL_7(H3CombatMonsterPanel *, hook->GetDefaultFunc(), panel,
                                               x, y, width, height, parent, type);
    if (result && type == EXPANDED_PANEL_TYPE && enabled)
    {
        auto &self = Get();
        self.BuildExtendedPanel(result);
        self.RegisterPanel(result);
    }
    return result;
}

void __stdcall MonPreview::H3CombatMonsterPanel_Dtor(HiHook *hook, H3CombatMonsterPanel *panel)
{
    auto &self = Get();
    self.UnregisterPanel(panel);

    THISCALL_1(void, hook->GetDefaultFunc(), panel);
}

void MonPreview::BuildExtendedPanel(H3CombatMonsterPanel *panel)
{
    if (!panel)
        return;

    if (!extensionBackground)
        CreatePanelBackground();

    for (H3DlgItem *item : panel->GetItems())
    {
        if (!item)
            continue;
        switch (item->GetID())
        {
        case NATIVE_MORALE_LABEL_ID:
            item->SetY(panel->GetY() + MORALE_LUCK_Y);
            break;
        case NATIVE_LUCK_LABEL_ID:
            item->SetY(panel->GetY() + MORALE_LUCK_Y + LINE_HEIGHT);
            break;
        case NATIVE_MORALE_ICON_ID:
        case NATIVE_LUCK_ICON_ID:
            item->HideDeactivate();
            break;
        default:
            if (item->GetID() >= NATIVE_SPELL_FIRST_ID && item->GetID() <= NATIVE_SPELL_LAST_ID)
                item->HideDeactivate();
            break;
        }
    }

    if (extensionBackground)
    {
        H3LoadedPcx *backgroundCopy = H3LoadedPcx::Create(h3_NullString,
                                                          extensionBackground->width,
                                                          extensionBackground->height);
        if (backgroundCopy)
        {
            extensionBackground->DrawToPcx(0, 0, extensionBackground->width, extensionBackground->height,
                                            backgroundCopy, 0, 0, TRUE);
            H3DlgPcx *background = H3DlgPcx::Create(0, BACKGROUND_SOURCE_Y + PANEL_HEIGHT_ADD,
                                                    backgroundCopy->width, backgroundCopy->height,
                                                    EXTENSION_BG_ID, nullptr);
            if (background)
            {
                background->SetPcx(backgroundCopy);
                AddPanelBackground(panel, background);
            }
            else
                backgroundCopy->Dereference();
        }
    }

    const mvText::Entry *const labels[BATTLE_PREVIEW_ROWS] = {
        &mvText::HEALTH_LEFT, &mvText::SPEED, &mvText::STATE, &mvText::RETALIATIONS,
        &mvText::SHOTS,       &mvText::CASTS, nullptr,        nullptr}; // 사기·행운은 원래 배너의 이름을 쓴다
    for (int row = 0; row < static_cast<int>(BATTLE_PREVIEW_ROWS); ++row)
    {
        const int id = ROW_FIRST_ITEM_ID + row * 2;
        if (labels[row])
            AddText(panel, TEXT_X, ROW_Y[row], TEXT_WIDTH, mvText::Get(*labels[row]), id, eTextAlignment::MIDDLE_LEFT);
        AddText(panel, TEXT_X, ROW_Y[row], TEXT_WIDTH, h3_NullString, id + 1, eTextAlignment::MIDDLE_RIGHT);
    }

    AddText(panel, SPELL_X, SPELL_TITLE_Y, SPELL_WIDTH, h3_NullString, SPELL_TITLE_ID, eTextAlignment::MIDDLE_CENTER);
    for (int row = 0; row < BATTLE_PREVIEW_SPELL_ROWS; ++row)
    {
        const int y = SPELL_Y + row * LINE_HEIGHT;
        const int id = SPELL_FIRST_ITEM_ID + row * 2;
        AddText(panel, SPELL_X, y, SPELL_WIDTH, h3_NullString, id, eTextAlignment::MIDDLE_LEFT);
        AddText(panel, SPELL_X, y, SPELL_WIDTH, h3_NullString, id + 1, eTextAlignment::MIDDLE_RIGHT);
    }
}

void __stdcall MonPreview::H3CombatMonsterPanel_Prepare(HiHook *hook, H3CombatMonsterPanel *panel,
                                                         H3CombatCreature *stack, H3Hero *hero)
{
    THISCALL_3(void, hook->GetDefaultFunc(), panel, stack, hero);
    if (panel && stack && creatureInfo::GetPluginSettings().showExpandedBattleMonsterPanel &&
        panel->GetHeight() > NATIVE_PANEL_HEIGHT)
        Get().UpdateExtendedPanel(panel, stack, hero);
}

void __stdcall MonPreview::H3DlgBasePanel_Redraw(HiHook *hook, H3DlgBasePanel *panel, BOOL8 redraw,
                                               int firstId, int lastId)
{
    // 게임은 배너를 보일 때 모든 항목을 다시 켠다. 글로 바꾼 그림들과, 다른 플러그인이 그 위에 얹은 것은
    // 그리기 직전에 다시 숨긴다.
    if (auto *items = Get().FindPanelItems(panel))
    {
        for (auto *item : items->nativeSpellItems)
            if (item)
                item->HideDeactivate();
        for (auto *item : items->moraleLuckIcons)
            if (item)
                item->HideDeactivate();
        HideOverlays(panel);
    }
    THISCALL_4(void, hook->GetDefaultFunc(), panel, redraw, firstId, lastId);
}

void MonPreview::UpdateExtendedPanel(H3CombatMonsterPanel *panel, H3CombatCreature *stack, H3Hero *hero)
{
    if (!panel || !stack)
        return;

    const auto *items = FindPanelItems(panel);
    if (!items)
        return;

    if (H3DlgPcx *background = items->background)
    {
        H3LoadedPcx *target = background->GetPcx();
        if (extensionBackground && target)
        {
            extensionBackground->DrawToPcx(0, 0, extensionBackground->width, extensionBackground->height,
                                            target, 0, 0, TRUE);
            const int player = ResolvePanelColor(stack, hero);
            if (player >= 0)
                background->AdjustColor(player);
        }
    }

    const auto value = [items](Row row) { return items->rows[static_cast<unsigned>(row)].value; };
    SetNumber(value(Row::HealthLeft), GetCurrentUnitHealth(stack));
    SetNumber(value(Row::Speed), stack->GetStackSpeed());
    SetText(value(Row::State), StateText(stack));
    if (stack->retaliations >= UNLIMITED_RETALIATIONS)
        SetText(value(Row::Retaliations), mvText::Get(mvText::UNLIMITED));
    else
        SetNumber(value(Row::Retaliations), stack->retaliations);
    if (stack->info.shooter)
        SetNumber(value(Row::Shots), stack->info.numberShots);
    else
        SetText(value(Row::Shots), "-");

    const bool caster = stack->info.spellCharges > 0 || (stack->type >= 0 &&
                        H3CreatureInformation::Get()[stack->type].spellCharges > 0);
    SetText(items->rows[static_cast<unsigned>(Row::Casts)].name,
            mvText::Get(caster ? mvText::CASTS : mvText::FIRST_COUNT));
    SetNumber(value(Row::Casts), caster ? stack->info.spellCharges : stack->numberAtStart);

    SetSigned(value(Row::Morale), stack->morale);
    SetSigned(value(Row::Luck), stack->luck);
    UpdateSpellRows(*items, stack);
}

// 걸린 마법을 한 줄에 하나씩: "마법의 힘   13". 이로운 마법은 초록, 해로운 마법은 주황.
// 칸이 모자라면 마지막 줄에 "외 3개" 처럼 적는다.
void MonPreview::UpdateSpellRows(const PanelItems &items, const H3CombatCreature *stack)
{
    // 유닛 정보창과 같은 목록 (ERM). ERM에 그 함수가 없으면 예전처럼 걸린 효과 칸을 그대로 보인다.
    std::vector<BannerSpellRow> erm;
    const bool fromErm = ErmSpellRows(stack, erm);
    const ActiveSpellList spells = fromErm ? ActiveSpellList{} : CollectActiveSpells(stack);
    const int count = fromErm ? static_cast<int>(erm.size()) : spells.count;
    SetText(items.spellTitle, Coloured(mvText::Get(mvText::SPELLS), "LightBlue").c_str());

    const int shown = count > BATTLE_PREVIEW_SPELL_ROWS ? BATTLE_PREVIEW_SPELL_ROWS - 1 : count;
    for (int row = 0; row < BATTLE_PREVIEW_SPELL_ROWS; ++row)
    {
        std::string name, turns;
        if (row < shown)
        {
            std::string plain, color;
            if (fromErm)
            {
                plain = erm[row].name;
                color = erm[row].color;
                turns = erm[row].turns;
            }
            else
            {
                const int spellId = spells.ids[row];
                if (HasVisibleSpellDuration(spellId) && stack->activeSpellDuration[spellId] > 0)
                    turns = std::to_string(stack->activeSpellDuration[spellId]);
                plain = SpellName(spellId);
                const int target = static_cast<int>(H3Spell::Get()[spellId].type);
                if (target)
                    color = std::string("{~") + (target > 0 ? GOOD_COLOR : BAD_COLOR) + "}";
            }
            H3FontLoader font(NH3Dlg::Text::TINY);
            const int turnsWidth = turns.empty() || !font.Get() ? 0 : font->GetMaxLineWidth(turns.c_str()) + 3;
            name = FitText(plain, SPELL_WIDTH - turnsWidth);
            if (!color.empty())
                name = color + name + "{~}";
        }
        else if (row == shown && count > shown)
        {
            char more[32];
            std::snprintf(more, sizeof(more), mvText::Get(mvText::MORE_SPELLS), count - shown);
            name = more;
        }
        else if (row == 0 && !count)
            name = mvText::Get(mvText::NO_SPELLS);
        SetText(items.spells[row].name, name.empty() ? h3_NullString : name.c_str());
        SetText(items.spells[row].value, turns.empty() ? h3_NullString : turns.c_str());
    }
}

} // namespace preview
