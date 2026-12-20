# Combat_MVBattleOptions (전투 옵션 창)

전투 화면의 톱니바퀴를 누르면 나오는 **전투 옵션** 창을 바꿉니다.

| 바뀐 곳 | 내용 |
|---|---|
| 유닛 정보 | "모든 자료", "마법 주문만" 두 줄을 없애고 **체력바** 한 줄만 둡니다. 왼쪽 체크 상자로 바로 켜고 끄며, 오른쪽 그림 버튼은 원래의 상세 옵션 창을 엽니다. 배너는 항상 "모든 자료"(큰 배너)로 나옵니다. |
| QUICK BATTLE | 확인 메시지에서 예를 누르면 설치된 플러그인의 Q 키 기능을 그대로 실행합니다. |
| RESET BATTLE | 확인 메시지에서 예를 누르면 승패를 가리지 않고 그 자리에서 전투 시작 전으로 되돌아가 처음부터 다시 싸웁니다. |

세 가지 모두 오른쪽 클릭을 하면 설명이 나옵니다.

## 단축키

| 키 | 옵션 창 안 | 전투 화면 |
|---|---|---|
| Q | QUICK BATTLE | 빠른 전투 (원래 플러그인의 기능 그대로) |
| B | RESET BATTLE | 전투 재시작 확인 메시지 |
| D | DEFAULT | (게임 원래 기능: 방어) |

Shift, Ctrl, Alt와 함께 누른 B는 건드리지 않습니다. 네트워크에서 사람끼리 싸울 때도 B 키는 동작하지 않습니다.

## 파일을 넣는 곳

| 받은 파일 | 넣는 곳 |
|---|---|
| `eraplugins\Combat_MVBattleOptions.era` | `Mods\Multiverse\EraPlugins\` |
| `Lang\mv_battle_options.json` | `Mods\Multiverse\Lang\` |
| `pac\MvBtlQck.def`, `pac\MvBtlRst.def` | Multiverse 모드의 **.pac 파일 안** (`icmaltq.def`를 넣은 것과 같은 방법) |

게임은 DEF 그림을 pac·lod 안에서만 읽습니다. `Data` 폴더에 낱개로 두면 읽지 못합니다. pac에 그림이 없으면 게임이 튕기지 않도록 그 버튼만 나오지 않습니다.

## 글 바꾸기: `Lang\mv_battle_options.json`

| 항목 | 나오는 곳 |
|---|---|
| `quick_battle.question` | QUICK BATTLE을 눌렀을 때의 확인 메시지 |
| `quick_battle.hint` | QUICK BATTLE 오른쪽 클릭 설명 |
| `quick_battle.not_possible` | 빠른 전투를 할 수 없을 때 (예: 사람끼리의 전투) |
| `restart.question` | RESET BATTLE을 눌렀을 때의 확인 메시지 |
| `restart.hint` | RESET BATTLE 오른쪽 클릭 설명 |
| `restart.not_possible` | 다시 시작할 수 없을 때 (예: 네트워크에서 사람끼리의 전투) |
| `health_bar.label` | 체크 상자 옆의 글씨 |
| `health_bar.hint` | 체크 상자 오른쪽 클릭 설명 |

- `\n`은 줄바꿈, `{글}`은 노란 글씨입니다.
- 항목을 지우거나 json이 없으면 플러그인 안의 기본 글이 나옵니다.

Q 키를 직접 눌렀을 때의 메시지는 이 파일이 아니라 원래 플러그인의 글(`wnd.json`의 `wnd.combat.finish_question`)입니다.

## 함께 있어야 하는 플러그인

ERA에 들어 있는 것들이라 보통은 그대로 두면 됩니다.

- 체력바: `Gameplay_GameplayEnhancementPlugin.era` (옛 이름 `GameplayEnhancementsPlugin.era`). 없으면 유닛 정보의 원래 두 줄이 그대로 남습니다.
- Q 키: `wog native dialogs.era`. 없으면 QUICK BATTLE이 "할 수 없습니다" 메시지를 보여 줍니다.
- 전투 다시하기: `BattleReplay.era` 또는 `Combat_BattleReplay.era`. 없으면 RESET BATTLE이 "할 수 없습니다" 메시지를 보여 줍니다.

ERA 2.255부터는 전투 옵션 창 자체가 새 "시스템 옵션" 창(`ERA_SystemOptionsExtension.era`)으로 바뀌었습니다. 그 창에서는 이 플러그인이 아무것도 바꾸지 않습니다.

## 전투 재시작이 움직이는 방식

1. 다시하기 플러그인에 "다시하기 단추가 눌렸다"고 알립니다. 거절하면 "할 수 없습니다" 메시지만 나오고 전투는 그대로 이어집니다.
2. 승패 처리(경험치, 전리품, 해골 부활, 결과 창, 패배 음악)를 거치지 않고 전장을 바로 닫습니다.
3. 다시하기 플러그인이 전투 전에 저장해 둔 영웅, 부대, 지휘관, 금을 되돌리고 전투를 다시 엽니다.

ERM에서는 `OnBeforeBattleReplay`와 `OnBattleReplay`가 나옵니다. `OnBeforeBattle`, `OnAfterBattle` 계열은 나오지 않습니다(결과 창의 다시하기 버튼과 같습니다). 전투 중에 ERM 변수에 기록한 것이 있으면 `!?FU(OnBattleReplay);`에서 처음 값으로 돌려 놓으세요.
