#pragma once
#include "pch.h"

#include <array>
#include <string>
#include <vector>

// 전장에서 부대에 마우스를 올렸을 때 영웅 초상화 아래에 나오는 배너
//   원래 게임의 큰 배너(78x288)를 세로로 늘려서 정보를 더 넣는다.
namespace preview
{
enum BattlePreviewItemId : int
{
    NATIVE_MORALE_LABEL_ID = 2210,
    NATIVE_MORALE_ICON_ID = 2211,
    NATIVE_LUCK_LABEL_ID = 2212,
    NATIVE_LUCK_ICON_ID = 2213,
    NATIVE_SPELL_FIRST_ID = 2215,
    NATIVE_SPELL_LAST_ID = 2218,
    ROW_FIRST_ITEM_ID = 4000,   // 줄 하나에 두 개: 이름, 값
    EXTENSION_BG_ID = 4090,
    SPELL_TITLE_ID = 4099,
    SPELL_FIRST_ITEM_ID = 4100  // 마법 한 줄에 두 개: 이름, 남은 턴
};

// 원래 배너에 있는 공격력·방어력·피해·생명력 아래에 더해지는 줄
enum class Row : unsigned
{
    HealthLeft, // 남은 생명력
    Speed,      // 속도
    State,      // 상태
    Retaliations,
    Shots,      // 발사횟수
    Casts,      // 마법횟수. 마법을 못 쓰는 유닛은 원래 수량
    Morale,     // 이름은 원래 게임의 "사기:" 를 그대로 쓴다
    Luck,
    Count
};

constexpr unsigned BATTLE_PREVIEW_ROWS = static_cast<unsigned>(Row::Count);
constexpr int BATTLE_PREVIEW_SPELL_ROWS = 8;

// 배너의 "적용된 마법" 한 줄. 모드의 ERM 함수 FU(Mv_AppliedSpellList)가 유닛 정보창과 같은 목록을 만들어 준다.
struct BannerSpellRow
{
    std::string name;  // 마법 이름 (정보창과 같음)
    std::string color; // 글자색 코드, 예: {~LightGreen}
    std::string turns; // 남은 턴 (숫자 또는 ∞)
};

// ERM 함수를 불러 목록을 받는다. 함수가 없으면(ERM을 아직 안 바꿨으면) false.
bool ErmSpellRows(const h3::H3CombatCreature *stack, std::vector<BannerSpellRow> &rows);
constexpr int NATIVE_PREVIEW_SPELL_ITEMS = NATIVE_SPELL_LAST_ID - NATIVE_SPELL_FIRST_ID + 1;

class MonPreview : public IGamePatch
{
    static MonPreview *instance;

    struct TextPair
    {
        H3DlgText *name = nullptr;
        H3DlgText *value = nullptr;
    };

    struct PanelItems
    {
        H3CombatMonsterPanel *panel = nullptr;
        H3DlgPcx *background = nullptr;
        std::array<TextPair, BATTLE_PREVIEW_ROWS> rows = {};
        H3DlgText *spellTitle = nullptr;
        std::array<TextPair, BATTLE_PREVIEW_SPELL_ROWS> spells = {};
        std::array<H3DlgItem *, 2> moraleLuckIcons = {};
        std::array<H3DlgItem *, NATIVE_PREVIEW_SPELL_ITEMS> nativeSpellItems = {};
    };

    std::vector<PanelItems> activePanels;
    H3LoadedPcx *extensionBackground = nullptr;

    virtual void CreatePatches() override;

    MonPreview();

    static H3CombatMonsterPanel *__stdcall H3CombatMonsterPanel_Ctor(HiHook *hook, H3CombatMonsterPanel *panel, int x,
                                                                     int y, int width, int height, H3BaseDlg *parent,
                                                                     DWORD type);
    static void __stdcall H3CombatMonsterPanel_Prepare(HiHook *hook, H3CombatMonsterPanel *panel,
                                                       H3CombatCreature *stack, H3Hero *hero);
    static void __stdcall H3CombatMonsterPanel_Dtor(HiHook *hook, H3CombatMonsterPanel *panel);
    static void __stdcall H3DlgBasePanel_Redraw(HiHook *hook, H3DlgBasePanel *panel, BOOL8 redraw,
                                             int firstId, int lastId);

    static void __stdcall OnBattleFinishedOrGameLeave(Era::TEvent *event);

    void ClearBattleResources();

    void RegisterPanel(H3CombatMonsterPanel *panel);
    void UnregisterPanel(H3CombatMonsterPanel *panel);
    static PanelItems CollectPanelItems(H3CombatMonsterPanel *panel);
    PanelItems *FindPanelItems(H3DlgBasePanel *panel);

    void CreatePanelBackground();
    void BuildExtendedPanel(H3CombatMonsterPanel *panel);
    void UpdateExtendedPanel(H3CombatMonsterPanel *panel, H3CombatCreature *stack, H3Hero *hero);
    static void UpdateSpellRows(const PanelItems &items, const H3CombatCreature *stack);

  public:
    static MonPreview &Get();
};

} // namespace preview
