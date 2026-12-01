# Combat_SmoothMissiles

전투에서 날아가는 미사일을 부드럽게 만드는 ERA 플러그인.

| 종류 | 대상 | 게임 함수 |
| --- | --- | --- |
| `archers` | 사격 부대(궁수, 석궁, 발리스타, 마고그·리치 등) | `army::animateMissile` |
| `towers` | 공성전 성 화살탑 | `combatManager::shootMissile` |
| `spells` | 매직 애로, 아이스 볼트, 디스럽팅 레이, 인챈터의 마법 화살 | `combatManager::shootAnimatedMissile` |
| `catapult` | 투석기, 사이클롭스의 성벽 공격 돌 | `combatManager::shootBallisticMissile` |

함께 바뀐 Combat_MvBattleErm v11의 `MVB_Missile`, `MVB_MissileStack`, `MVB_MissilePx`도 같은 설정 파일을 읽어 부드럽게 날아간다.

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

```json
{
  "smooth_missiles": {
    "enabled": 1,
    "max_speed": 2000,
    "min_frame_ms": 4,
    "archers": 1,
    "towers": 1,
    "spells": 1,
    "catapult": 1,
    "mvb": 1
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

각 종류의 처음 두 번 비행은 이런 줄이 추가된다.

```
archers: 12 game positions, 44 in-between pictures, 20.0 ms per step, period 13 ms
```

- `in-between pictures`가 0보다 크면 작동하는 것이다.
- `not the known one`, `sprite draw call not found`이 보이면 다른 모드가 그 함수를 고친 것이라 그 종류는 건드리지 않은 상태다.
- `another hook sits on the ... draw call`, `unknown battle window offset`, `not on the battlefield` 등이 보이면 그 줄을 그대로 알려주면 맞출 수 있다.

## 적용되지 않는 것

- 광선형 사격(대마법사, 비홀더 등)과 라이트닝 볼트·체인 라이트닝: 날아가는 그림이 아니라 선을 긋는 효과라 해당 없음.
- 빠른 전투(화면 없는 전투): 게임이 미사일을 그리지 않으므로 아무것도 하지 않는다.
