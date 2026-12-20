#pragma once
#include "pch.h"

#include <cstring>

// 이 플러그인이 새로 쓰는 글. Lang\combat_mvstackinfodlg.json 의 mv_stackinfo.* 에서 읽는다.
// json 이 없거나 항목이 빠져 있으면 열쇠 이름("eci.com..." 같은 글씨)이 화면에 나오지 않도록 아래의 기본 글을 쓴다.
// (기본 글은 게임이 쓰는 CP949 로 적어 둔 것이다. 뜻은 옆의 주석 참고)
namespace mvText
{
struct Entry
{
    const char *key;
    const char *fallback;
};

constexpr Entry HEALTH_LEFT = {"mv_stackinfo.banner.health_left", "\263\262\300\272\273\375\270\355:"}; // 남은생명:
constexpr Entry SPEED = {"mv_stackinfo.banner.speed", "\274\323\265\265:"}; // 속도:
constexpr Entry STATE = {"mv_stackinfo.banner.state", "\273\363\305\302:"}; // 상태:
constexpr Entry RETALIATIONS = {"mv_stackinfo.banner.retaliations", "\271\335\260\335:"}; // 반격:
constexpr Entry SHOTS = {"mv_stackinfo.banner.shots", "\271\337\273\347:"}; // 발사:
constexpr Entry CASTS = {"mv_stackinfo.banner.casts", "\270\266\271\375:"}; // 마법:
constexpr Entry FIRST_COUNT = {"mv_stackinfo.banner.first_count", "\277\370\267\241\274\366\267\256:"}; // 원래수량:
constexpr Entry UNLIMITED = {"mv_stackinfo.banner.unlimited", "\241\304"}; // ∞
constexpr Entry SPELLS = {"mv_stackinfo.banner.spells", "\300\373\277\353\265\310 \270\266\271\375"}; // 적용된 마법
constexpr Entry NO_SPELLS = {"mv_stackinfo.banner.no_spells", "(\276\370\300\275)"}; // (없음)
constexpr Entry MORE_SPELLS = {"mv_stackinfo.banner.more_spells", "\277\334 %d\260\263"}; // 외 %d개
constexpr Entry BEFORE = {"mv_stackinfo.banner.state_before", "{~Cyan}\307\340\265\277 \300\374{~}"}; // {~Cyan}행동 전{~}
constexpr Entry WAITING = {"mv_stackinfo.banner.state_waiting", "{~y}\264\353\261\342\301\337{~}"}; // {~y}대기중{~}
constexpr Entry DEFENDING = {"mv_stackinfo.banner.state_defending", "\271\346\276\356"}; // 방어
constexpr Entry DONE = {"mv_stackinfo.banner.state_done", "\307\340\265\277 \263\241"}; // 행동 끝
constexpr Entry MORALE_HINT = {"mv_stackinfo.window.morale_hint", "{~y}\277\354\305\254\270\257{~}: \273\347\261\342\277\241 \277\265\307\342\300\273 \301\330 \277\344\300\316 \272\270\261\342"}; // {~y}우클릭{~}: 사기에 영향을 준 요인 보기
constexpr Entry LUCK_HINT = {"mv_stackinfo.window.luck_hint", "{~y}\277\354\305\254\270\257{~}: \307\340\277\356\277\241 \277\265\307\342\300\273 \301\330 \277\344\300\316 \272\270\261\342"}; // {~y}우클릭{~}: 행운에 영향을 준 요인 보기

inline const char *Get(const Entry &entry)
{
    const char *text = Era::tr(entry.key);
    return !text || !*text || !std::strcmp(text, entry.key) ? entry.fallback : text;
}
} // namespace mvText
