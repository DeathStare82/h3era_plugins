# Combat_UnrestrictedQuicksandLandMine

모래늪(Quicksand)과 지뢰(Land Mine)에서 "적에게 전장 지형이 고향인 부대가 있으면" 걸리는 제한을 없애는 ERA 플러그인.

- **지뢰**: 적에게 고향 지형 부대가 하나라도 있어도 언제나 시전된다. 깔린 지뢰는 적에게 보이지 않고, 밟으면 평소처럼 터진다.
- **모래늪**: 적에게 고향 지형 부대가 있어도 모래늪이 적에게 드러나지 않는다. 적 AI가 모래늪을 보고 돌아가지 못한다.
- 공성전도 같다. 공성전에서는 전장 지형이 마을의 고향 지형이라 그 마을 종족 부대가 늘 "고향 지형"으로 잡히는데, 이것도 더 이상 영향을 주지 않는다.
- 다른 마법, 고향 지형 보너스(+1 공격/방어/속도), 타워 마을 해자 지뢰는 그대로다.

## 원인: 바닐라가 하는 일

전투 관리자(`combatManager`)는 전투 시작 때 진영마다 "고향 지형 부대가 하나라도 있는가"를 1바이트로 기록한다(`m_onNativeTerrain[2]`, 오프셋 `+0x1329C`, H3API의 `_f_1329C`). 이 값을 읽는 곳은 세 군데뿐이다(homm3-decomp `src/spells.cpp`).

| 함수 | 하는 일 |
| --- | --- |
| `initiateSpell` (지뢰) | 적 진영 바이트가 1이면 "유효한 대상이 없습니다" 메시지를 띄우고 시전 취소 |
| `castSpell` (모래늪) | 적 진영 바이트를 장애물의 `isVisible`에 복사 → 적 진영 전체에 보임 |
| `castSpell` (지뢰) | 위와 같음. 그리고 `checkLandmine`은 보이는 지뢰를 그 진영에게는 절대 터뜨리지 않음 |

## 구현

| 훅 | ERA 주소 | 내용 |
| --- | --- | --- |
| `combatManager::initiateSpell` (HiHook, thiscall, 인자 2개) | `0x59EF60` | 모래늪·지뢰일 때만, 호출 동안 두 진영 바이트를 0으로 보이게 함 |
| `combatManager::castSpell` (HiHook, thiscall, 인자 6개) | `0x5A0140` | 모래늪·지뢰일 때만, 호출 동안 두 진영 바이트를 0으로 보이게 함 |

호출이 끝나면 원래 값을 바로 되돌리므로 다른 기능은 아무 변화가 없다. `castSpell`은 영웅, AI, 부대, ERM 시전이 모두 지나가는 곳이라 누가 걸든 똑같이 적용된다.

### 주소 근거

homm3-decomp(GOG Complete 4.0 빌드)의 `spells.obj`는 ERA보다 `0x310` 낮다. H3API에 있는 같은 오브젝트의 함수 네 개가 모두 이 차이로 맞는다.

- `LoadSpell` 0x59EF60 = decomp `initiateSpell` 0x59EC50 + 0x310
- `CastSpell` 0x5A0140 = decomp `castSpell` 0x59FE30 + 0x310
- `CanCastSpellAtCoord` 0x5A3CD0 = decomp `validSpellTarget` 0x5A39C0 + 0x310
- 0x5A7BF0 = decomp `modifySpellDamage` 0x5A78E0 + 0x310

플러그인은 시작할 때 실행 파일 바이트로 한 번 더 확인한다: 두 함수 본문에서 `+0x1329C`(또는 `+0x1329D`)를 쓰는 명령 수(예상: `initiateSpell` 1, `castSpell` 2). 0이면 그 함수는 훅을 걸지 않고 로그만 남긴다.

## 설정

ERA JSON(모드의 `Lang/*.json`)에서 읽는다. 키가 없으면 기본값(모두 1). 이 폴더의 `Lang/unrestricted_quicksand_landmine.json`이 기본값 그대로의 예시다.

```json
{
  "unrestricted_quicksand_landmine": {
    "enabled": 1,
    "quicksand": 1,
    "land_mine": 1
  }
}
```

| 키 | 의미 |
| --- | --- |
| `enabled` | 0이면 플러그인 전체를 끔 |
| `quicksand` | 0이면 모래늪은 바닐라대로(적에게 고향 부대가 있으면 드러남) |
| `land_mine` | 0이면 지뢰는 바닐라대로(적에게 고향 부대가 있으면 시전 불가) |

## 설치

빌드 결과 `Combat_UnrestrictedQuicksandLandMine.era`를 `Mods\<모드 이름>\eraplugins\`에, `Lang\unrestricted_quicksand_landmine.json`을 `Mods\<모드 이름>\Lang\`에 넣는다. JSON은 설정을 바꾸고 싶을 때만 필요하다.

## 확인 방법

게임 실행 후 ERA 로그(`Debug\Era\log.txt`)에서 `UnrestrictedQuicksandLandMine`을 찾는다. 정상이라면 다음과 같은 줄이 있다.

```
native terrain flag reads: initiateSpell 1 (expected 1), castSpell 2 (expected 2); quicksand 1, land_mine 1
```

숫자가 0이면 그 함수가 이 실행 파일에서 예상과 다르다는 뜻이고, 해당 부분은 적용되지 않는다.
