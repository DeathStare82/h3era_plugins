// PowEffectGuard.hpp - 히어로즈3 멀티버스 / 주문 효과 번호 보호 훅
//
// 0x468570 = combatManager::PowEffect (H3API: H3CombatManager::ApplyAnimationToLastHitArmy)
//
// 원본 함수는 "효과 없음"으로 -1만 인정한다. -2 이하는 그대로 MagicAni[-2]를 읽으므로
// DEF 이름이 NULL이면 LoadDef(NULL) -> strncpy(buf, NULL, 12) -> 0x00619076 크래시가 난다.
// 또 -1만 넘겨도 CastSpell이 미리 켜 둔 bShowPowEffect(+0x20) 때문에 마지막에 로드된
// 효과 DEF(예: 86번)가 그려지거나, 로드된 것이 없으면 0x0043E4D1에서 크래시가 난다.
//
// 이 훅을 넣으면 ERM의 "SS#:X-2"가 "효과 애니메이션 없음"이라는 뜻으로 안전하게 동작한다.
// -1과 정상 번호는 원본 그대로 통과시킨다.
//
// 사용법: 프로젝트의 framework.h(H3API + patcher_x86) 다음에 include 하고,
//         _PI를 만든 뒤 PowEffectGuard::Install(_PI); 를 한 번 호출한다.
#pragma once

namespace PowEffectGuard
{
// H3CombatCreature::fireShieldAnimation (+0x20). 원래 이름은 bShowPowEffect
inline void HideSpellEffect(h3::H3CombatManager *mgr)
{
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < 21; ++i)
            mgr->stacks[side][i].fireShieldAnimation = false;
}

inline bool IsBrokenIndex(const int anim)
{
    if (anim == -1)
        return false; // 원본이 처리하는 정상 값
    if (anim < -1)
        return true;
    // 테이블 주소는 게임 코드에서 읽는다 (WoG나 다른 플러그인이 옮긴 테이블도 따라감)
    return h3::H3MagicAnimation::Get()[anim].defName == nullptr;
}

inline void __stdcall PowEffect(HiHook *h, h3::H3CombatManager *mgr, int anim, const int showHit)
{
    if (IsBrokenIndex(anim))
    {
        HideSpellEffect(mgr);
        anim = -1;
    }
    THISCALL_3(void, h->GetDefaultFunc(), mgr, anim, showHit);
}

inline void Install(PatcherInstance *pi)
{
    pi->WriteHiHook(0x468570, SPLICE_, EXTENDED_, THISCALL_, (void *)PowEffect);
}
} // namespace PowEffectGuard
