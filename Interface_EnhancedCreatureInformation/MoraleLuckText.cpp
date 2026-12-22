#include "pch.h"
#include "MoraleLuckText.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace h3;

// 게임은 영웅의 사기·행운 요인 설명을 이렇게 만든다 (hero::getMoraleDescription / getLuckDescription):
//   요인마다 arraytxt.txt 의 한 줄을 붙이고("초급 지휘력 +1") 그 수치를 더해 간다. 기술 줄의 수치는 1/2/3 으로 고정이다.
//   마지막에 "영웅의 수치(hero::getMorale / getLuck) - 더한 값"이 남으면 "다음 전투까지 일시적으로 +1" 줄을 붙인다.
// 모드가 지휘력·행운을 다른 곳에서 계산하면(영웅의 수치에는 기술이 빠지고 전투에서 2/4/6 이 더해지는 식) 이 나머지가
// 기술 몫만큼 틀어져서, 아무 일도 없었는데 "-3 다음 전투까지 일시적으로" 같은 줄이 생긴다.
// 그래서 여기서는 게임이 만든 글을 받아,
//   1) 기술 줄의 숫자를 json 의 수치로 바꾸고,
//   2) 마지막 "일시적으로" 줄을 떼어 낸 뒤, 영웅에게 정말 있는 일시적인 효과로 다시 만든다.
//      일시적인 효과는 영웅의 moraleBonus / luckBonus 에 쌓인다(사원·샘물·이벤트 등, 0x11A / 0x11B).
//      방문한 곳은 따로 줄이 있으니(사원 방문 +1 등, 영웅 플래그 0x105) 그 몫을 빼고 남은 것만 적는다.
namespace
{
constexpr DWORD MORALE_DESCRIPTION = 0x4DC590; // std::string hero::getMoraleDescription()
constexpr DWORD LUCK_DESCRIPTION = 0x4DCD30;   // std::string hero::getLuckDescription()
constexpr DWORD ARRAY_TEXT = 0x6A60AC;         // arraytxt.txt
constexpr int LAST_REMAINDER = 1000;

struct Kind
{
    const char *jsonKey;
    eSecondary skill;
    DWORD powerTable;  // 수준마다의 수치 int[4]: 없음, 초급, 중급, 고급
    int textRow;       // arraytxt.txt: 요인 설명이 시작하는 줄 (0부터 셈)
    int basicText;     // 거기서부터 "초급 기술 +1" 까지. 중급, 고급이 이어진다
    int negativeText;  // "다음 전투까지 일시적으로 -%d"
    int positiveText;  // "다음 전투까지 일시적으로 +%d"
};

constexpr Kind MORALE = {"mv_stackinfo.skill_power.leadership", eSecondary::LEADERSHIP, 0x63E9A8, 85, 20, 24, 25};
constexpr Kind LUCK = {"mv_stackinfo.skill_power.luck", eSecondary::LUCK, 0x63E998, 59, 15, 19, 20};

const char *ArrayText(int row)
{
    H3TextFile *file = *reinterpret_cast<H3TextFile **>(ARRAY_TEXT);
    const char *text = file && row >= 0 && static_cast<UINT32>(row) < file->Size() ? file->begin()[row] : nullptr;
    return text ? text : "";
}

// 그 기술의 전문가는 레벨마다 5%씩 더 받는다 (게임의 계산과 같음)
int WithSpecialty(const Kind &kind, const H3Hero *hero, int power)
{
    const H3HeroSpecialty &specialty = H3HeroSpecialty::Get()[hero->id];
    if (specialty.type == eHeroSpecialty::SKILL && specialty.bonusId == static_cast<UINT32>(kind.skill))
        power = static_cast<int>((hero->level * 0.05f + 1.0f) * power);
    return power;
}

// 화면에 적을 값: json 의 "2, 4, 6". 없거나 "0" 이면 게임의 표를 읽는다.
int SkillPower(const Kind &kind, const H3Hero *hero, int level)
{
    int power = reinterpret_cast<const int *>(kind.powerTable)[level];
    const char *text = Era::tr(kind.jsonKey);
    if (text && std::strcmp(text, kind.jsonKey))
    {
        int values[3] = {};
        if (std::sscanf(text, "%d , %d , %d", &values[0], &values[1], &values[2]) == 3 && values[level - 1] > 0)
            power = values[level - 1];
    }
    return WithSpecialty(kind, hero, power);
}

// 방문 플래그와 그 줄의 수치 (게임의 설명 함수와 같은 순서, arraytxt.txt 의 줄과 같은 수치)
struct Flag
{
    DWORD bit;
    int value;
};
constexpr Flag MORALE_FLAGS[] = {{0x2000000, 1}, {0x4, 1},    {0x80, 1},     {0x100, 1},    {0x4000000, 2}, {0x400, -1},
                                 {0x200, -1},    {0x40, 1},   {0x800, -1},   {0x10000, 1},  {0x4000, 1},    {0x200000, -3}};
constexpr Flag LUCK_FLAGS[] = {{0x8, 2},          {0x10, 1},   {0x20, -1},   {0x8000000, 1}, {0x10000000, 2},
                               {0x20000000, 3},   {0x1000, -2}, {0x2000, 1}, {0x8000, 1},    {0x10000, 1}};

template <size_t N> int FlagSum(const DWORD flags, const Flag (&list)[N])
{
    int sum = 0;
    for (const Flag &flag : list)
        if (flags & flag.bit)
            sum += flag.value;
    return sum;
}

// 영웅에게 있는 일시적인 효과 가운데, 방문한 곳의 줄로 이미 적히지 않은 것
int TemporaryRest(const Kind &kind, const H3Hero *hero)
{
    const DWORD flags = *reinterpret_cast<const DWORD *>(reinterpret_cast<const BYTE *>(hero) + 0x105);
    if (kind.skill == eSecondary::LEADERSHIP)
        return hero->moraleBonus - FlagSum(flags, MORALE_FLAGS);
    return hero->luckBonus - FlagSum(flags, LUCK_FLAGS);
}

std::string Format(const char *format, int value)
{
    char buffer[512];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

// 글에 "%d" 가 하나만 있는가 (다른 서식이 섞여 있으면 쓰지 않는다)
bool HasOneNumber(const char *format)
{
    const char *percent = std::strchr(format, '%');
    return percent && percent[1] == 'd' && !std::strchr(percent + 1, '%');
}

bool EndsWith(const std::string &text, const std::string &end)
{
    return !end.empty() && text.size() >= end.size() && !text.compare(text.size() - end.size(), end.size(), end);
}

void FixDescription(const Kind &kind, const H3Hero *hero, H3String *out)
{
    if (!hero || !out || !out->String())
        return;
    const int level = hero->secSkill[static_cast<int>(kind.skill)];
    if (level < 1 || level > 3)
        return;
    const int power = SkillPower(kind, hero, level);

    std::string text = out->String();
    const std::string line = ArrayText(kind.textRow + kind.basicText + level - 1);
    const size_t at = line.empty() ? std::string::npos : text.find(line);
    const size_t sign = line.find_last_of("+-");
    if (at == std::string::npos || sign == std::string::npos || sign + 1 >= line.size() ||
        line[sign + 1] < '0' || line[sign + 1] > '9')
        return; // 글이 예상과 다르면 손대지 않는다

    // 마지막의 "일시적으로" 줄을 떼어 낸다 (게임이 센 나머지는 쓰지 않는다)
    const char *const positive = ArrayText(kind.textRow + kind.positiveText);
    const char *const negative = ArrayText(kind.textRow + kind.negativeText);
    if (!HasOneNumber(positive) || !HasOneNumber(negative))
        return;
    int rest = 0;
    for (int value = 1; value <= LAST_REMAINDER && !rest; ++value)
    {
        const std::string plus = Format(positive, value), minus = Format(negative, value);
        if (EndsWith(text, plus))
        {
            rest = value;
            text.resize(text.size() - plus.size());
        }
        else if (EndsWith(text, minus))
        {
            rest = -value;
            text.resize(text.size() - minus.size());
        }
    }

    size_t digits = sign + 1;
    while (digits < line.size() && line[digits] >= '0' && line[digits] <= '9')
        ++digits;
    text.replace(at, line.size(), line.substr(0, sign) + Format("%+d", power) + line.substr(digits));

    // 영웅에게 정말 있는 일시적인 효과만 다시 적는다
    rest = TemporaryRest(kind, hero);
    if (rest)
        text += Format(rest > 0 ? positive : negative, std::abs(rest));
    out->Assign(text.c_str());
}

H3String *__stdcall GetMoraleDescription(HiHook *hook, H3Hero *hero, H3String *out)
{
    H3String *result = THISCALL_2(H3String *, hook->GetDefaultFunc(), hero, out);
    FixDescription(MORALE, hero, out);
    return result;
}

H3String *__stdcall GetLuckDescription(HiHook *hook, H3Hero *hero, H3String *out)
{
    H3String *result = THISCALL_2(H3String *, hook->GetDefaultFunc(), hero, out);
    FixDescription(LUCK, hero, out);
    return result;
}
} // namespace

void MoraleLuckText_HooksInit(PatcherInstance *pi)
{
    pi->WriteHiHook(MORALE_DESCRIPTION, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(GetMoraleDescription));
    pi->WriteHiHook(LUCK_DESCRIPTION, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(GetLuckDescription));
}
