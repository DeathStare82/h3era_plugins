# Combat_MVBattleOptions (전투 옵션 창)

전투 화면의 톱니바퀴를 누르면 나오는 **전투 옵션** 창을 바꿉니다.

| 바뀐 곳 | 내용 |
|---|---|
| 유닛 정보 | "모든 자료", "마법 주문만" 두 줄을 없애고 **체력바** 한 줄만 둡니다. 왼쪽 체크 상자(게임의 원래 체크 상자 그림)로 바로 켜고 끄며, 글씨 바로 오른쪽의 그림 버튼은 원래의 상세 옵션 창을 엽니다. 창 그림에 새겨진 빈 네모 두 칸은 오른쪽 가죽 무늬를 가져와, 테두리의 밝기를 주변과 맞춰(경계가 보이지 않게) 덮습니다. 배너는 항상 "모든 자료"(큰 배너)로 나옵니다. |
| 볼륨 막대 | 왼쪽 두 번째·세 번째 막대의 제목이 비어 있으면 "음악 볼륨", "효과음 볼륨"을 넣습니다. 게임의 글(GenrlTxt.txt)에 제목이 있으면 그것을 그대로 둡니다. |
| QUICK BATTLE | 확인 메시지에서 예를 누르면 설치된 플러그인의 Q 키 기능을 그대로 실행합니다. 버튼을 누르면 다른 버튼처럼 그 자리에서 어두워집니다. |
| RESET BATTLE | 확인 메시지에서 예를 누르면 승패를 가리지 않고 그 자리에서 전투 시작 전으로 되돌아가 처음부터 다시 싸웁니다. |

세 가지 모두 오른쪽 클릭을 하면 설명이 나옵니다.

## 단축키

| 키 | 옵션 창 안 | 전투 화면 |
|---|---|---|
| Q | QUICK BATTLE | 빠른 전투 (원래 플러그인의 기능 그대로) |
| B | RESET BATTLE | 전투 재시작 확인 메시지 |
| D | DEFAULT | (게임 원래 기능: 방어) |
| N | — | 지도에서 N을 누를 때와 같은 질문 뒤 새 게임 화면으로 (Ctrl+N은 묻지 않음) |

Shift, Ctrl, Alt와 함께 누른 B는 건드리지 않습니다. 네트워크에서 사람끼리 싸울 때도 B 키는 동작하지 않습니다.
N 키는 지도에서처럼 네트워크 게임과 핫시트 게임에서는 동작하지 않습니다. 질문 글은 게임의 GenrlTxt.txt 69번째 줄(지도의 N과 같은 글)입니다.

"예"를 누르면 이렇게 나갑니다.

1. 전투 화면이 승패 없이 닫힙니다 (전투 재시작과 같은 방법).
2. 전투 뒤처리(결과 창, 경험치, 영웅 사망, 전리품, 전투 후 스크립트)는 하나도 하지 않고, 전투 전에 바뀐 게임 상태(전투 중 표시, 차례인 플레이어, 마우스 모양, 게임 시계 등)만 원래대로 돌려 놓습니다.
3. 지도에서 N을 누른 것과 똑같이 지도를 닫고 새 게임 화면으로 갑니다.

ERA 3.9.14 이후 버전에 있는 "게임 메뉴로 바로 나가기" 기능이 있으면 그것을 먼저 씁니다. Multiverse의 ERA처럼 그 기능이 없는 버전에서는 위의 방법을 씁니다.

스크립트(ERM)가 일으킨 전투처럼 ERA의 스크립트 코드가 지도와 전투 사이에 걸려 있으면, 그것을 건너뛰면 스크립트 상태가 꼬일 수 있어서 나가지 않고 "이 전투에서는 새 게임 화면으로 바로 나갈 수 없습니다" 메시지만 띄웁니다. 이때는 전투가 끝난 뒤 지도에서 N을 누르면 됩니다.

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
| `new_game.not_possible` | 전투 중 N으로 새 게임 화면에 갈 수 없을 때 (예: 스크립트가 일으킨 전투) |
| `health_bar.label` | 체크 상자 옆의 글씨 |
| `health_bar.hint` | 체크 상자 오른쪽 클릭 설명 |
| `volume.music_title` | 두 번째 막대의 제목 (게임의 제목이 비어 있을 때만) |
| `volume.sound_title` | 세 번째 막대의 제목 (게임의 제목이 비어 있을 때만) |

- `\n`은 줄바꿈, `{글}`은 노란 글씨입니다.
- 항목을 지우거나 json이 없으면 플러그인 안의 기본 글이 나옵니다.

Q 키를 직접 눌렀을 때의 메시지는 이 파일이 아니라 원래 플러그인의 글(`wnd.json`의 `wnd.combat.finish_question`)입니다.

## 함께 있어야 하는 플러그인

ERA에 들어 있는 것들이라 보통은 그대로 두면 됩니다.

- 체력바: `Gameplay_GameplayEnhancementPlugin.era` (옛 이름 `GameplayEnhancementsPlugin.era`) 또는 ERA 2.268부터의 `ERA_SystemOptionsExtension.era`. 체크 상자는 설치된 쪽의 스위치를 모두 함께 켜고 끕니다(게임 강화 플러그인은 `Runtime\game_enhancement_mod.ini`, 시스템 옵션 플러그인은 자기 설정 파일에 저장). 둘 다 없으면 유닛 정보의 원래 두 줄이 그대로 남습니다.
- Q 키: `wog native dialogs.era`. 없으면 QUICK BATTLE이 "할 수 없습니다" 메시지를 보여 줍니다.
- 전투 다시하기: `BattleReplay.era` 또는 `Combat_BattleReplay.era`. 없으면 RESET BATTLE이 "할 수 없습니다" 메시지를 보여 줍니다.

ERA 2.255부터는 전투 옵션 창 자체가 새 "시스템 옵션" 창(`ERA_SystemOptionsExtension.era`)으로 바뀌었습니다. 그 창에서는 이 플러그인이 아무것도 바꾸지 않습니다.

## 전투 재시작이 움직이는 방식

1. 다시하기 플러그인에 "다시하기 단추가 눌렸다"고 알립니다. 거절하면 "할 수 없습니다" 메시지만 나오고 전투는 그대로 이어집니다.
2. 승패 처리(경험치, 전리품, 해골 부활, 결과 창, 패배 음악)를 거치지 않고 전장을 바로 닫습니다.
3. 다시하기 플러그인이 전투 전에 저장해 둔 영웅, 부대, 지휘관, 금을 되돌리고 전투를 다시 엽니다.

ERM 트리거는 결과 창의 다시하기 버튼을 눌렀을 때와 똑같습니다.

| 트리거 | 재시작할 때 |
|---|---|
| `!?BF`(OnSetupBattlefield), OnBeforeBattlefieldVisible, OnBattlefieldVisible, `!?BR`와 전투 중의 모든 트리거 | 다시 뜹니다 |
| OnBeforeBattleReplay, OnBattleReplay | 뜹니다 |
| OnBeforeBattle 계열(`!?BA0`), OnAfterBattle 계열(`!?BA1`) | 뜨지 않습니다 |

그래서 `!?BF`에서 값을 정하는 스크립트는 고칠 것이 없습니다. OnBeforeBattle 계열에서만 값을 정하고 전투 중에 그 값을 바꾸는 경우에만 `!?FU(OnBattleReplay);`가 필요합니다.

## 체크 상자가 안 보일 때: `Runtime\mv_battle_options.log`

전투 옵션 창을 처음 열 때 게임 폴더의 `Runtime\mv_battle_options.log`에 체력바 줄을 만든 결과가 적힙니다(체력바 스위치를 찾지 못하면 창을 열 때마다 다시 적습니다).
체크 상자가 보이지 않으면 이 파일을 보내 주세요. 어느 플러그인이 상세 옵션 버튼을 만들었는지, 체력바 스위치를 어떤 방법으로 찾았는지(또는 왜 못 찾았는지)가 들어 있습니다.
