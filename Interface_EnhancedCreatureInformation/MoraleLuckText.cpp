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
//   영웅의 수치는 기술 표(0x63E9A8 / 0x63E998)를 읽는다.
// 여기서는 게임이 만든 글을 받아, 기술 줄의 숫자를 json 의 수치로 바꾸고 마지막 줄을 다시 계산한다.
// 마지막 줄에서는 게임의 표 때문에 생긴 차이(표의 수치 - 1/2/3)만 뺀다. 모드가 표를 2/4/6 으로 바꿨으면 그 차이가
// 사라지고, 표를 그대로 두고 다른 곳에서 2/4/6 을 쓰면 게임의 나머지(진짜 일시적인 효과)가 그대로 남는다.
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

// 게임이 영웅의 수치를 셀 때 쓰는 값: 기술 표
int TablePower(const Kind &kind, const H3Hero *hero, int level)
{
    return WithSpecialty(kind, hero, reinterpret_cast<const int *>(kind.powerTable)[level]);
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
    const int shown = level; // 게임이 그 줄에 적고 더한 수치
    const int power = SkillPower(kind, hero, level);
    if (power == shown && TablePower(kind, hero, level) == shown)
        return;

    std::string text = out->String();
    const std::string line = ArrayText(kind.textRow + kind.basicText + level - 1);
    const size_t at = line.empty() ? std::string::npos : text.find(line);
    const size_t sign = line.find_last_of("+-");
    if (at == std::string::npos || sign == std::string::npos || sign + 1 >= line.size() ||
        line[sign + 1] < '0' || line[sign + 1] > '9')
        return; // 글이 예상과 다르면 손대지 않는다

    // 마지막의 "일시적으로" 줄을 떼어 내고 남은 수치를 다시 센다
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

    // 게임의 나머지에서 표 때문에 생긴 차이만 뺀다 (json 의 수치가 아니라 표의 수치로)
    rest -= TablePower(kind, hero, level) - shown;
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
