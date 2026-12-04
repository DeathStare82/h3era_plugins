# Combat_SmoothMissiles

전투에서 날아가는 미사일을 부드럽게 만드는 ERA 플러그인.

| 종류 | 대상 | 게임 함수 |
| --- | --- | --- |
| `archers` | 사격 부대(궁수, 석궁, 발리스타, 마고그·리치 등) | `army::animateMissile` |
| `towers` | 공성전 성 화살탑 | `combatManager::shootMissile` |
| `spells` | 매직 애로, 아이스 볼트, 디스럽팅 레이, 인챈터의 마법 화살 | `combatManager::shootAnimatedMissile` |
| `catapult` | 투석기, 사이클롭스의 성벽 공격 돌 | `combatManager::shootBallisticMissile` |

함께 바뀐 Combat_MvBattleErm v11의 `MVB_Missile`, `MVB_MissileStack`, `MVB_MissilePx`도 같은 설정 파일을 읽어 부드럽게 날아간다.

그리고 **광선 사격(레이저)의 굵기**를 전체 또는 크리처별로 정할 수 있고, 다 그려진 레이저가 **화면에 머무는 시간**을 정할 수 있다 (아래 "레이저").

- 게임이 일정 거리씩 건너뛰며 그리는 미사일 사이사이에 **중간 위치를 시간에 맞춰 더 그려 넣는다.** 비행 시간은 그대로다.
- 전투 속도가 아주 빠를 때는 미사일이 화면에 거의 안 보일 만큼 순식간에 지나가므로, **미사일만** 정해 둔 속도(`max_speed`)보다 빨라지지 않게 할 수 있다. 다른 전투 애니메이션 속도는 바뀌지 않는다.
- 미사일 그림(DEF), 각도·애니메이션 프레임, 출발·도착 위치, 효과음, 데미지는 모두 게임 그대로다.

## 왜 끊겨 보이나: 게임이 하는 일

homm3-decomp(`src/army.cpp`, `src/cmbtmgr.cpp`, 네 함수 모두 원본과 100% 일치)를 보면 게임은 이렇게 미사일을 날린다.

```
한 단계마다: 이전 위치 지우기 → 일정 거리 이동 → 그리기 → 화면 갱신 → 대기
한 단계 대기 = 전투속도계수 × 기준 시간      ← 속도 설정은 이 대기 시간만 바꾼다
```

| 종류 | 한 단계 거리 | 기준 시간 |
| --- | --- | --- |
| 사격 부대, 화살탑 | 40픽셀 | 33ms |
| 투사형 마법 | 31픽셀 | 33ms (그림 프레임도 단계마다 넘어감) |
| 투석기 | 20픽셀 (포물선) | 100ms (그림 프레임도 단계마다 넘어감) |

전투 속도를 올려도 한 번에 움직이는 거리는 그대로고, 대기만 짧아진다. ERA의 빠른 속도에서는 화살 대기가 0~6ms라서, 480픽셀 사격 한 번이 4~72ms 만에 끝난다. 모니터(60Hz)는 16.7ms마다 한 장을 보여주므로 미사일이 한두 번 깜빡이고 끝난다. 반대로 느린 속도에서는 투석기 돌이 100ms마다 20픽셀씩, 1초에 10번만 움직인다.

그래서 프레임을 더 넣는 것만으로는 한계가 있다. 비행이 모니터 몇 장 분량보다 짧으면 넣은 프레임이 화면에 나올 시간 자체가 없다. 이럴 때는 미사일 비행이 조금이라도 길어져야 보인다. 그 역할을 `max_speed`가 한다.

| 화살 한 단계 대기 (480픽셀 사격) | 게임 그대로 | `max_speed` 0 (보간만) | 기본값 `max_speed` 2000 |
| --- | --- | --- | --- |
| 33ms (원작 속도 1) | 396ms, 40px씩 점프 | 396ms, 약 6px씩 | 같음 |
| 13ms (원작 속도 3) | 156ms, 40px씩 | 156ms, 약 15px씩 | 233ms, 약 8px씩 |
| 3~6ms (ERA 빠른 속도) | 36~72ms, 40px씩 | 변화 없음 | 약 225ms, 약 8px씩 |
| 0ms (ERA 최고 속도) | 약 4ms | 변화 없음 | 약 220ms, 약 8px씩 |

(시간 기반 시뮬레이션 값. 실제 게임에서는 화면 갱신 비용에 따라 조금 다르다.)

## 구현

| 훅 | ERA 주소 | 내용 |
| --- | --- | --- |
| `army::rangeAttack`의 `animateMissile` 호출 (HiHook CALL) | `0x43F6FC` | 사격 부대 미사일 비행의 시작과 끝 |
| `combatManager::shootMissile` 시작 (HiHook SPLICE, 인자 6개) | `0x467E00` | 화살탑 비행의 시작과 끝 |
| `combatManager::shootAnimatedMissile` 시작 (HiHook SPLICE, 인자 7개) | `0x467990` | 투사형 마법 비행의 시작과 끝 |
| `combatManager::shootBallisticMissile` 시작 (HiHook SPLICE, 인자 5개) | `0x4675E0` | 투석기 비행의 시작과 끝 |
| 각 비행 루프의 `CSprite::Draw`(`0x47B610`) 호출 (HiHook CALL, 인자 14개) | 사격 부대 `0x43F4AA`, 나머지는 시작할 때 함수 안에서 찾음 | 게임이 다음 위치를 그리기 직전에 중간 위치들을 시간에 맞춰 보여준 뒤, 게임 위치를 제때 그리게 함 |

- 그리는 순간 게임의 화면 버퍼는 이전 위치와 새 위치 모두 깨끗한 배경이다. 플러그인은 중간 위치마다 배경을 직접 저장·복원하므로 잔상이 남지 않는다.
- 중간 위치는 게임의 두 위치를 잇는 직선 위에 있어서, 언제나 게임이 다음에 갱신하는 영역(이전 위치 + 새 위치) 안에 들어간다. 투석기 돌은 20픽셀마다 꺾이는 포물선 근사가 된다.
- 프레임이 넘어가는 미사일(마법, 투석기)은 중간 그림에 게임이 마지막으로 그린 프레임을 쓴다. 프레임이 넘어가는 빠르기는 게임과 같다.
- 게임의 저장 버퍼, 화면 갱신 영역, 대기는 건드리지 않는다.
- 첫 단계의 실제 대기 시간을 재서 한 단계 시간으로 쓴다. 게임 코드의 속도표 읽기(ERA_SystemOptionsExtension이 바꾼 표 포함)로 계산한 값을 상한으로 쓴다.
- HD 모드처럼 전투 창이 큰 화면 가운데에 있을 때도, 그림이 들어가는 버퍼 위치로 화면 좌표를 계산한다. 예상과 다른 구조면 그 비행은 게임에 그대로 맡기고 로그를 남긴다.

### 주소 근거

homm3-decomp(GOG Complete 4.0)의 오브젝트는 ERA와 일정한 차이로 놓여 있다.

- `army.obj`는 `0x2E0` 높다: `animateMissile` 0x43F2C0 → 0x43EFE0, `rangeAttack` 0x43F900 → 0x43F620 (MvBattleErm의 사격 행운 훅 주소).
- `cmbtmgr.obj`는 `0x420` 높다: `damageWall` 0x465990 → 0x465570, `powEffect` 0x468990 → 0x468570, `raiseSkeletons` 0x469F20 → 0x469B00, `isQuickCombat` 0x46A4A0 → 0x46A080 (H3API·MvBattleErm 주소와 일치). 그래서 `shootBallisticMissile` 0x467A00 → 0x4675E0, `shootAnimatedMissile` 0x467DB0 → 0x467990, `shootMissile` 0x468220 → 0x467E00.
- 네 루프의 속도표 재배치(0x43F675, 0x4684B6, 0x467FED, 0x467B7B)가 이 차이로 정확히 ERA_SystemOptionsExtension이 고쳐 쓰는 주소 `0x43F392`, `0x468093`, `0x467BCA`, `0x467758`(+3)가 된다. 플러그인은 시작할 때 이 명령어 바이트를 확인하고, 다르면 그 종류는 건드리지 않는다.

## 설정

ERA JSON(모드의 `Lang/*.json`)에서 읽는다. 키가 없으면 아래 기본값.

**숫자도 반드시 큰따옴표로 감싼다** (`"1"`, `"2000"`). 따옴표 없이 `1`처럼 쓰면 게임 실행 때 오류가 난다.

```json
{
  "smooth_missiles": {
    "enabled": "1",
    "max_speed": "2000",
    "min_frame_ms": "4",
    "archers": "1",
    "towers": "1",
    "spells": "1",
    "catapult": "1",
    "mvb": "1",
    "ray_hold_ms": "150",
    "ray_thickness": {
      "start": "0",
      "end": "0",
      "creatures": {
        "75": { "start": "0", "end": "0" }
      }
    }
  }
}
```

| 키 | 의미 |
| --- | --- |
| `enabled` | 0이면 전체를 끔 (MvBattleErm 미사일도 예전 방식) |
| `max_speed` | 미사일 최고 속도(초당 픽셀). 0이면 게임 속도 그대로 두고 프레임만 채운다. 값이 작을수록 느리고 잘 보인다. 참고: 원작 속도 1 화살 = 약 1200, 속도 2 = 약 2000, 속도 3 = 약 3000 |
| `min_frame_ms` | 중간 그림 사이 최소 간격(ms). 기본 4. 0이면 가능한 한 자주 그린다. 컴퓨터가 느리면 8~16으로 올린다 |
| `archers`, `towers`, `spells`, `catapult` | 0이면 그 종류만 게임 그대로 |
| `mvb` | 0이면 MvBattleErm의 `MVB_Missile` 계열만 예전 방식 |

추천 값: 잘 보이게 1500, 기본 2000, 빠르게 3000. 숫자를 바꾼 뒤 게임을 다시 시작하면 적용된다.

## 레이저

광선 사격 크리처(대마법사, 비홀더, 이블 아이, 사이킥·매직 엘리멘탈, 그리고 광선 플래그가 있는 모드 크리처)의 레이저.

### 머무는 시간 `ray_hold_ms`

게임은 레이저를 쏘는 쪽에서 맞는 쪽으로 몇 토막씩 늘려 그리고, **끝에 닿는 순간 곧바로 전장을 다시 그려 레이저를 지운다**(homm3-decomp `combatManager::doBolt`의 마지막 부분). 사이에 기다림이 전혀 없어서, 빠른 전투 속도에서는 모니터가 레이저를 반쯤 자란 상태로 잡거나 아예 못 잡는다. 그래서 "목표까지 안 닿고 중간에 끊기는" 것처럼, 또는 "너무 잠깐 깜빡이는" 것처럼 보인다. 레이저 자체는 늘 목표 중심 2픽셀 안까지 그려진다.

플러그인은 레이저가 목표에 닿은 직후, 지우기 직전에 **레이저 전체를 화면에 한 번 더 내보내고 `ray_hold_ms` 동안 그대로 둔다.**

| 값 | 결과 |
| --- | --- |
| `"0"` | 게임 그대로(닿자마자 지움) |
| `"150"` (기본) | 다 그려진 레이저가 0.15초 보임 |
| `"300"`~`"500"` | 확실히 보임. 사격 한 번이 그만큼 길어진다 |

- 전투 속도 옵션과 상관없이 정한 시간만큼 머문다.
- 머무는 동안 쏜 부대는 공격 동작 중간 모습으로 멈춰 있다가, 레이저가 지워진 뒤 동작을 마저 끝낸다(게임 순서 그대로).
- 레이저가 자라나는 속도는 게임 그대로다(전투 속도를 따름).

### 굵기 `ray_thickness`

레이저 굵기를 픽셀 단위로 정한다.

| 키 | 의미 |
| --- | --- |
| `ray_thickness.start` | 쏘는 쪽 굵기. 0 = 게임 기본(5) |
| `ray_thickness.end` | 맞는 쪽 굵기. 0 = 게임 기본(4). 레이저는 start에서 end로 점점 바뀐다 |
| `ray_thickness.creatures."번호".start` / `.end` | 그 크리처만 따로. 0이면 위의 전체 값을 따른다 |

- 범위는 1~40픽셀.
- 크리처 번호: 대마법사 35, 비홀더 74, 이블 아이 75, 사이킥 엘리멘탈 120, 매직 엘리멘탈 121. 모드 크리처는 그 크리처의 번호.
- 예: 이블 아이만 굵게 → `"creatures": { "75": { "start": "12", "end": "10" } }`. 여러 크리처는 쉼표로 이어 쓴다: `{ "74": {...}, "75": {...} }`
- 색: 대마법사는 초록, 비홀더·이블 아이·엘리멘탈은 흰색 그라데이션, 그 밖의 광선 크리처는 게임이 검정 한 색으로 그린다.
- 초록·흰색은 게임 색상표가 5단계뿐이라 원래는 10픽셀까지만 제대로 그려진다. 10보다 굵게 하면 플러그인이 같은 그라데이션을 굵기에 맞춰 늘린 자체 색상표를 쓰게 한다(10픽셀 이하는 원래 색 그대로). 다른 모드가 레이저 그리기 함수를 통째로 바꿔 놓았으면 안전하게 10픽셀에서 멈추고 로그에 남긴다.

### 구현

- `army::animateMissile`의 광선 분기는 `doBolt(1, 시작, 끝, 0, 0, 5, 4, 색, ...)`를 부른다(homm3-decomp `src/army.cpp`). 플러그인은 이 호출(함수 안에서 찾음, HiHook CALL, 인자 17개)에서 굵기 두 값만 바꾼다.
- ERA 주소: `doBolt` 0x5A5F30, `drawBolt` 0x5A5750 (spells.obj, decomp + 0x310). `doBolt`의 속도표 읽기 0x5A601C가 ERA_SystemOptionsExtension이 고쳐 쓰는 주소와 맞는 것으로 확인한다.
- 넓은 색상표: decomp의 `reloc-aliases.tsv`에 나온 `drawBolt`의 표 주소 6곳(흰색 0x5A5920/0x5A58EF/0x5A58DA, 초록 0x5A5978/0x5A5947/0x5A5934 = 표 +0/+1/+2)을 확인한 뒤 플러그인 표로 바꾼다. 게임의 원래 색상표 자체는 건드리지 않는다.
- 머무는 시간: `combatManager::drawFrame`(0x493FC0) 앞에 HiHook SPLICE를 건다. 크리처 레이저의 `doBolt`가 실행 중이고, 호출한 곳(리턴 주소)이 `doBolt` 안(0x5A5F30~0x5A64F2)인 첫 번째 호출 = 레이저를 지우는 호출에서만, 레이저 영역 전체를 화면에 내보내고 기다린다. 그 밖의 모든 전장 다시 그리기는 그대로 지나간다. H2SpellEffects가 직접 부르는 번개(`doBolt`)는 이 경로가 아니라 영향이 없다.

## 설치

빌드 결과 `Combat_SmoothMissiles.era`를 `Mods\<모드 이름>\eraplugins\`에, `Lang\smooth_missiles.json`을 `Mods\<모드 이름>\Lang\`에 넣는다. `MVB_Missile`도 부드럽게 하려면 Combat_MvBattleErm v11(`Combat_MvBattleErm.era`)로 바꿔 넣는다.

## 확인 방법

게임 실행 후 ERA 로그(`Debug\Era\log.txt`)에서 `SmoothMissiles`를 찾는다. 정상이라면 종류마다 한 줄씩 있다.

```
archers: draw call 0x43F4AA (to 0x47B610), period 13 ms
towers: draw call 0x...... (to 0x47B610), period 13 ms
spells: draw call 0x...... (to 0x47B610), period 13 ms
catapult: draw call 0x...... (to 0x47B610), period 40 ms
```

레이저는 `rays: doBolt call 0x... , thickness ..., hold 150 ms` 줄이 있으면 준비된 것이다. `ray hold: battlefield redrawn from 0x... during a ray, not held`가 보이면 다른 모드가 전장 다시 그리기를 먼저 가로채고 있어 머무는 시간이 적용되지 않은 것이니 그 줄을 알려준다. 굵기를 바꾼 레이저를 쏘면 처음 세 번은 `creature 75: thickness 12 -> 10 (game 5 -> 4)` 같은 줄이 남는다.

각 종류의 처음 두 번 비행은 이런 줄이 추가된다.

```
archers: 12 game positions, 44 in-between pictures, 20.0 ms per step, period 13 ms
```

- `in-between pictures`가 0보다 크면 작동하는 것이다.
- `not the known one`, `sprite draw call not found`이 보이면 다른 모드가 그 함수를 고친 것이라 그 종류는 건드리지 않은 상태다.
- `another hook sits on the ... draw call`, `unknown battle window offset`, `not on the battlefield` 등이 보이면 그 줄을 그대로 알려주면 맞출 수 있다.

## 적용되지 않는 것

- 광선형 사격의 "부드럽게": 날아가는 그림이 아니라 선을 긋는 효과라 해당 없음(굵기만 조절).
- 체인 라이트닝의 굵기: 지금은 바꾸지 않는다.
- 빠른 전투(화면 없는 전투): 게임이 미사일을 그리지 않으므로 아무것도 하지 않는다.
