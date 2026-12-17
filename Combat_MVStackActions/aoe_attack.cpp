// dllmain.cpp : Определяет точку входа для приложения DLL.
#include "pch.h"
#include <array>
#include <string>

namespace switcher
{
namespace aoe
{

// Строки из JSON
constexpr LPCSTR SINGULAR_HINT_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.singular";
constexpr LPCSTR PLURAL_HINT_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.plural";
constexpr LPCSTR DESC_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.desc";
constexpr LPCSTR DESC_ON_TARGET_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.descOnTarget";
constexpr LPCSTR OFF_DESC_ON_TARGET_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.offDescOnTarget";
constexpr LPCSTR CANNOT_SHOOT_HINT_FORMAT_NAME_JSON_KEY_FORMAT = "jsMod.shotAtArea.hintFormat.cannotShootHint";

#define o_NetworkGame *(bool *)0x69959C

// Является ли атака атакой по стене.
// Если является, второй параметр функции отрисовки выстрела будет считаться элементом замка.
// Если по гексу - будет считаться гексом.
// Обычный выстрел.
#define ST_USUAL 0
// Выстрел по стене.
#define ST_WALL 1
// Выстрел по гексу.
#define ST_HEX 2
int ShotType = ST_USUAL;
bool areaShotEnabled = true;
// Стороны в бою.
#define ATTACKER 0 // Атакующий
#define DEFENDER 1 // Защищающийся

// Атакующий - для выбора цели площадного выстрела.
H3CombatCreature *AreaShotDlg_Attacker;
// Есть ли лук снайпера у атакующего - для выбора цели площадного выстрела.
bool AreaShotDlg_Has_Bow_S = false;
// Последний выбранный гекс выбора цели площадного выстрела.
int AreaShotDlg_LastSelectedHexIx = -1;
// Cache the actual hover separately: an invalid hex has no selectable target.
int AreaShotDlg_LastHoveredHexIx = -2;
const char *ReadTextOrDefault(const char *key, const char *fallback)
{
    bool translated = false;
    const char *value = EraJS::read(key, translated);
    return translated && value && value[0] ? value : fallback;
}

// Заполнение памяти с автоматическим приведением типов.
#define MemSet(ptr, value, size) memset((void *)(ptr), (char)(value), (size_t)(size))
// Обнуление памяти с автоматическим приведением типов.
#define MemZero(ptr, size) MemSet(ptr, 0, size)

// #define o_GetIngameCursorPos(px, py) STDCALL_2(void, 0x50D700, px, py)
//  Получение имени существа по его номеру и количеству.
#define GetCreatureName(Type, Count) FASTCALL_2(char *, 0x43FE20, (int)Type, (int)Count)

bool CanShoot(H3CombatCreature *stack, int /*aim*/)
{
    return ActionSwitcher::CanShootNormally(stack) != FALSE;
}

// Рядом ли стоят гексы.
// TODO: добавить inline к H3CombatManager
BOOL8 HexesAreNear(H3CombatManager *bm, int hex1_id, int hex2_id)
{
    return THISCALL_3(BOOL8, 0x4670A0, bm, hex1_id, hex2_id);
}
// Расстояние между гексами.
int HexesDist(int hex1_id, int hex2_id)
{
    return FASTCALL_2(int, 0x469250, hex1_id, hex2_id);
}
void GetCombatCursorPosition(int &x, int &y)
{
    H3POINT::GetCursorPosition(x, y);
    x += P_CombatManager->dlg->GetX();
    y += P_CombatManager->dlg->GetY();
}

////////////////////////////////////////////////////////////// HOOKS

// Устанавливаем подсказку площадного выстрела при наступлении хода существа
_LHF_(LoHook_PrepareAction_LichMagogCast)
{
    if (!areaShotEnabled)
        return EXEC_DEFAULT;
    // 10103D10

    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->ebx);

    // Бой отрисовывается и это человек за этим компьютером.
    if (!P_CombatManager->IsHiddenBattle() && P_CombatManager->isNotAI[P_CombatManager->currentActiveSide] &&
        (!o_NetworkGame ||
         THISCALL_2(BOOL8, 0x4CE630, P_Game->Get(), P_CombatManager->heroOwner[P_CombatManager->currentActiveSide])))
    {
        // Стек может стрелять по площади.
        if (IsAvailable(stack))
        {
            // Стек может стрелять.
            if (CanShoot(stack, 0))
            {
                // Читаем строку из json
                const bool isSingle = stack->numberAlive == 1;
                const char *hintFormat = ReadTextOrDefault(isSingle ? SINGULAR_HINT_FORMAT_NAME_JSON_KEY_FORMAT
                                                                    : PLURAL_HINT_FORMAT_NAME_JSON_KEY_FORMAT,
                                                           "%s can fire an area shot.");
                // Пишем подсказку в лог.
                sprintf(h3_TextBuffer, hintFormat, isSingle ? stack->info.nameSingular : stack->info.namePlural);
                P_CombatManager->AddStatusMessage(h3_TextBuffer);
            }
        }
    }

    return EXEC_DEFAULT;
}

// Убираем невозможность стрельбы в произвольный гекс для площадного выстрела.
_LHF_(LoHook_MakeAttack_LichMagogCast)
{
    // 10103A10

    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);

    // Стек может стрелять площадным выстрелом по пустым гексам и по себе.
    if (areaShotEnabled && stack->info.fireballAttack)
    {
        c->return_address = 0x4457D4;

        return NO_EXEC_DEFAULT;
    }
    else
    {
        return EXEC_DEFAULT;
    }
}

// Убираем невозможность стрельбы не в стек для площадного выстрела.
_LHF_(LoHook_Shot_LichMagogCast_Allow)
{
    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);

    // Стек может стрелять площадным выстрелом по пустым гексам и по себе.
    if (areaShotEnabled && stack->info.fireballAttack)
    {
        // Нет целевого стека
        if (c->ecx < 0 || stack->_f_14 < 0) // targetStackIndex
        {
            // Нет целевого стека.
            PtrAt(c->ebp - 4) = 0;

            // Берём целевой гекс для вычисления необходимости поворота.
            c->eax = stack->battlefieldDestination;

            // Восстанавливаем затёртую команду.
            c->ecx = (_ptr_)P_CombatManager->Get();

            // Пропускаем станадртное взятие стека и его гекса.
            c->return_address = 0x43FEF1;

            return NO_EXEC_DEFAULT;
        }
        else
        {
            // Восстанавливаем затёртую команду.
            c->edx = stack->_f_14;

            // Пропускаем стандартную проверку.
            c->return_address = 0x43FEAA;

            return NO_EXEC_DEFAULT;
        }
    }
    else
    {
        return EXEC_DEFAULT;
    }
}

// Убираем двойную стрельбу для площадного выстрела.
_LHF_(LoHook_DoubleShot_LichMagogCast)
{
    if (!areaShotEnabled)
        return EXEC_DEFAULT;
    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);

    // Запрещаем двойной выстрел.
    if (!c->ebx || stack->info.fireballAttack)
    {
        c->flags.ZF = true;
        c->flags.SF = false;
        c->flags.CF = false;
        c->flags.OF = false;

        return NO_EXEC_DEFAULT;
    }

    return EXEC_DEFAULT;
}

// Отрисовка полёта снаряда - перенаправляем на гекс.
void __stdcall HiHook_Shot_DrawBullet_ToHex(HiHook *h, H3CombatCreature *this_, H3CombatCreature *enemy)
{
    if (!areaShotEnabled)
    {
        THISCALL_2(void, h->GetDefaultFunc(), this_, enemy);
        return;
    }
    // Aim at the selected hex even when it is occupied: the rear half of a
    // double-wide creature must not move the impact to its front/center.
    if (this_->info.fireballAttack && this_->battlefieldDestination >= 0 && this_->battlefieldDestination < 187)
    {
        const int previousShotType = ShotType;
        ShotType = ST_HEX;
        THISCALL_2(void, h->GetDefaultFunc(), this_, &P_CombatManager->squares[this_->battlefieldDestination]);
        ShotType = previousShotType;
    }
    // Обычная стрельба.
    else
    {
        THISCALL_2(void, h->GetDefaultFunc(), this_, enemy);
    }
}

// ---------------------------------------------------------------------------------------------
// The explosion of an area shot (army::rangeAttack 0x43F620, as homm3-decomp's army.cpp shows it): after the missile,
// the Magogs' branch plays the Fireball effect and the Liches' branch the Death Cloud effect, frame by frame, with
// combatManager::DrawSpellEffect (0x494F30) at coordinates taken from the target stack (MidX / MidY). For a shot
// at a hex the plugin gives those coordinates with the two coordinate hooks below, which write them where an old
// build kept them: in this game they missed (the Liches' cloud appeared beside the hex, the Magogs' fireball not at
// all); they stay only so that a shot at an empty hex never asks a missing target for MidX. So in every shot
// (HiHook_RangeAttack, whoever made it an area shot), every DrawSpellEffect call that comes from the shot function
// itself gets the aimed hex's centre (the game's own "centred on a hex" spell placement: square y - 37 - height / 2),
// the hex that is also the centre of the shot's damage. The game's later explosions on every stack hit (PowEffect,
// from other functions) stay the game's. If the shot function drew no frame at all, the plugin draws the same effect
// on the hex when the shot ends, with the game's own drawing routines (Lang json area_shot_fx).
// ---------------------------------------------------------------------------------------------
namespace
{
std::string seenSplashDef[2]; // the game's own DEF names (fire, death), as it loaded them for its shots

constexpr UINT COMBAT_FINISHED = 0x132F8; // the battle is over: nothing is drawn any more
constexpr UINT COMBAT_VISIBLE = 0x13300;  // 0x493FC0 draws nothing while this is 0
constexpr UINT REDRAW = 0x493FC0;         // combatManager::DrawFrame(update, limitCreature, limitDraw, delay, bg, wait)
constexpr UINT DRAW_EFFECT = 0x494F30;    // combatManager::DrawSpellEffect(sprite, frame, x, y, flip, alpha)
constexpr UINT UPDATE_COMBAT_AREA = 0x493300; // combatManager::UpdateCombatArea(): the battlefield onto the screen
constexpr INT HEX_CENTER_UP = 37;         // the centre of a hex is 37 px above its square's y (the game: 16 + 21)

void NoteNativeSplash(AreaShotType type, H3LoadedDef *def)
{
    if (def && (type == AreaShotType::FIRE || type == AreaShotType::DEATH))
    {
        LPCSTR name = def->GetName();
        if (name && name[0])
            seenSplashDef[type == AreaShotType::DEATH ? 1 : 0] = name;
    }
}

bool ReadablePointer(const void *pointer, size_t size)
{
    return pointer && !IsBadReadPtr(pointer, size);
}

// The spell whose effect the game's shot plays (army::rangeAttack): Fireball for the Magogs, Death Cloud (76) for
// the Liches.
INT SplashSpell(AreaShotType type)
{
    return type == AreaShotType::DEATH ? eSpell::DEATH_CLOUD : eSpell::FIREBALL;
}

std::string SplashDef(AreaShotType type)
{
    const bool death = type == AreaShotType::DEATH;
    // 1. the Lang json; 2. the game's own table (the spell's effect, as the shot loads it); 3. what the game loaded
    // for an earlier shot.
    LPCSTR configured = ReadTextOrDefault(death ? "mv_stack_actions.area_shot_fx.death"
                                                : "mv_stack_actions.area_shot_fx.fire",
                                          "");
    if (configured && configured[0])
        return configured;
    const H3Spell *spell = H3Spell::Get() + SplashSpell(type);
    // animationIndex is unsigned: "no effect" (-1) is a huge number here, and H3API's own "< 0" test misses it.
    if (ReadablePointer(spell, sizeof(*spell)) && spell->animationIndex < 200)
    {
        const H3MagicAnimation *anim = H3MagicAnimation::GetAnim(SplashSpell(type));
        if (ReadablePointer(anim, sizeof(*anim)) && ReadablePointer(anim->defName, 1) && anim->defName[0])
            return anim->defName;
    }
    return seenSplashDef[death ? 1 : 0];
}

std::string SplashSound(AreaShotType type)
{
    const bool death = type == AreaShotType::DEATH;
    LPCSTR configured = ReadTextOrDefault(death ? "mv_stack_actions.area_shot_fx.death_sound"
                                                : "mv_stack_actions.area_shot_fx.fire_sound",
                                          "");
    if (configured && configured[0])
        return configured;
    const H3Spell *spell = H3Spell::Get() + SplashSpell(type);
    if (ReadablePointer(spell, sizeof(*spell)) && ReadablePointer(spell->soundName, 1))
        return spell->soundName;
    return std::string();
}

bool BattleIsDrawn(H3CombatManager *manager)
{
    const BYTE *base = reinterpret_cast<const BYTE *>(manager);
    return manager && manager->dlg && !*reinterpret_cast<const INT *>(base + COMBAT_FINISHED) &&
           *reinterpret_cast<const INT *>(base + COMBAT_VISIBLE) && !manager->IsHiddenBattle();
}
} // namespace

void PlaySplash(H3CombatManager *manager, AreaShotType type, INT hex)
{
    if (!manager || hex < 0 || hex >= 187 || !BattleIsDrawn(manager))
        return;
    const std::string name = SplashDef(type);
    if (name.empty())
    {
        source::DebugLog("area splash: no DEF for type %d", static_cast<INT>(type));
        return;
    }
    H3LoadedDef *def = H3LoadedDef::Load(name.c_str());
    if (!def)
    {
        source::DebugLog("area splash: %s did not load", name.c_str());
        return;
    }
    INT frames = 0;
    if (def->groups && def->groupsCount > 0 && (!def->activeGroups || def->activeGroups[0]) && def->groups[0])
        frames = def->groups[0]->count;
    source::DebugLog("area splash (plugin): %s, %d frames, hex %d", name.c_str(), frames, hex);
    if (frames > 0)
    {
        const H3CombatSquare &square = manager->squares[hex];
        const INT x = square.x - def->widthDEF / 2;
        const INT y = square.y - def->heightDEF / 2 - HEX_CENTER_UP;
        const std::string sound = SplashSound(type);
        if (!sound.empty())
            H3SoundManager::Get()->PlaySoundAsync(sound.c_str());
        INT delay = atoi(ReadTextOrDefault("mv_stack_actions.area_shot_fx.delay", "100"));
        if (delay <= 0)
            delay = 100;
        for (INT frame = 0; frame < frames; ++frame)
        {
            // Exactly the game's own explosion loop (army::rangeAttack): the battlefield with the frame's wait
            // (DrawFrame scales it by the combat speed), the effect's frame on it, then the battlefield onto the
            // screen. The same routines as the game's shot, so the picture lands where the game's would.
            THISCALL_7(void, REDRAW, manager, 0, 0, 0, delay, 1, 1);
            THISCALL_7(INT, DRAW_EFFECT, manager, def, frame, x, y, 0, 0);
            THISCALL_1(void, UPDATE_COMBAT_AREA, manager);
        }
        THISCALL_7(void, REDRAW, manager, 1, 0, 0, 0, 1, 0);
    }
    def->Dereference();
}

namespace
{
constexpr UINT RANGE_ATTACK = 0x43F620;       // army::rangeAttack(target), thiscall (homm3-decomp 0x43F900 - 0x2E0)
constexpr UINT RANGE_ATTACK_END = 0x43FE19;   // its size: 0x7F9
constexpr UINT DRAW_SPELL_EFFECT = DRAW_EFFECT; // homm3-decomp 0x4953B0 - 0x480, as 0x493FC0 = 0x494440 - 0x480

// The shot being fired: from the start of the shot function until it returns. active = its explosion (if it has
// one) goes on hex.
struct SplashShot
{
    bool active = false;
    AreaShotType type = AreaShotType::NONE; // the plugin's kind for the shooter (for the plugin's own drawing)
    INT hex = -1;
    INT framesPlaced = 0;
};
SplashShot splashShot;
bool placementHooked = false;

INT __stdcall HiHook_DrawSpellEffect(HiHook *h, H3CombatManager *manager, H3LoadedDef *sprite, INT frame, INT x, INT y,
                                     INT flipped, INT alpha)
{
    if (splashShot.active && sprite && manager && splashShot.hex >= 0 && splashShot.hex < 187)
    {
        const UINT from = static_cast<UINT>(h->GetReturnAddress());
        if (from > RANGE_ATTACK && from <= RANGE_ATTACK_END)
        {
            const H3CombatSquare &square = manager->squares[splashShot.hex];
            if (splashShot.framesPlaced == 0)
                source::DebugLog("area splash (game): frame %d of a %dx%d effect, game x/y %d/%d -> %d/%d (hex %d)",
                                 frame, sprite->widthDEF, sprite->heightDEF, x, y, square.x - sprite->widthDEF / 2,
                                 square.y - sprite->heightDEF / 2 - HEX_CENTER_UP, splashShot.hex);
            x = square.x - sprite->widthDEF / 2;
            y = square.y - sprite->heightDEF / 2 - HEX_CENTER_UP;
            ++splashShot.framesPlaced;
        }
    }
    return THISCALL_7(INT, h->GetDefaultFunc(), manager, sprite, frame, x, y, flipped, alpha);
}

// The hex is one of the stack's own (the front or, for a two-hex creature, the rear one).
bool StandsOn(const H3CombatCreature *stack, INT hex)
{
    if (stack->position == hex)
        return true;
    return stack->info.doubleWide && stack->GetSecondSquare() == hex;
}

// army::rangeAttack(target): every shot, whoever decided its kind (this plugin's DispatchAreaDamage, Combat_
// MvStackAbility's MSA_SetStackAreaShot, typhonz.era or the game's own Magogs and Liches). Its explosion loop is
// the only place the shot function draws a spell effect, and the hex the shot is aimed at
// (battlefieldDestination: army::attack_hex writes it just before, as the plugin's area mode does for an empty hex)
// is the centre of the shot's damage too. A target that does not stand there (some other way into the shot) keeps
// the game's own placement.
INT __stdcall HiHook_RangeAttack(HiHook *h, H3CombatCreature *shooter, H3CombatCreature *target)
{
    splashShot = SplashShot{};
    if (placementHooked && areaShotEnabled && shooter)
    {
        const INT hex = shooter->battlefieldDestination;
        if (hex >= 0 && hex < 187 && (!target || StandsOn(target, hex)))
        {
            splashShot.active = true;
            splashShot.hex = hex;
            splashShot.type = GetAreaShotType(shooter);
        }
    }
    const INT result = THISCALL_2(INT, h->GetDefaultFunc(), shooter, target);
    const SplashShot shot = splashShot;
    splashShot = SplashShot{};
    if (shot.active && (shot.type == AreaShotType::FIRE || shot.type == AreaShotType::DEATH))
    {
        source::DebugLog("area shot ended: type %d, hex %d, game frames placed %d", static_cast<INT>(shot.type),
                         shot.hex, shot.framesPlaced);
        // The game drew no frame of the explosion (no effect for the spell, or a mod took its drawing away): the
        // plugin draws it on the hex now, with the game's own drawing routines.
        if (shot.framesPlaced == 0 && atoi(ReadTextOrDefault("mv_stack_actions.area_shot_fx.empty_hex", "1")))
            PlaySplash(P_CombatManager->Get(), shot.type, shot.hex);
    }
    return result;
}

// A call to the routine from inside the shot function: the game's explosion loop is where the plugin expects it.
bool ShotCallsDrawSpellEffect()
{
    INT calls = 0;
    for (UINT at = RANGE_ATTACK; at + 5 <= RANGE_ATTACK_END; ++at)
        if (ByteAt(at) == 0xE8 && at + 5 + DwordAt(at + 1) == DRAW_SPELL_EFFECT)
            ++calls;
    return calls > 0;
}
} // namespace

bool SplashHooked()
{
    return placementHooked;
}

// Координаты анимации выстрела магога.
_LHF_(LoHook_Coords_MagogCast)
{
    NoteNativeSplash(AreaShotType::FIRE, reinterpret_cast<H3LoadedDef *>(c->ebx));
    if (!areaShotEnabled)
        return EXEC_DEFAULT;
    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);

    // The splash center is the clicked hex, including an occupied rear hex.
    if (stack->info.fireballAttack && stack->battlefieldDestination >= 0 && stack->battlefieldDestination < 187)
    {
        // Целевой гекс.
        H3CombatSquare *tar_hex = &P_CombatManager->squares[stack->battlefieldDestination];

        // Def анимации.
        H3LoadedDef *def = reinterpret_cast<H3LoadedDef *>(c->ebx);

        // X-координата.
        IntAt(c->ebp - 0x10) = tar_hex->x - def->widthDEF / 2;

        // Y-координата.
        c->ecx = tar_hex->y - def->heightDEF / 2 - 37; // Центр гекса вместо низа

        // Пропускаем стандартное взятие координат.
        c->return_address = 0x43F7EF;

        return NO_EXEC_DEFAULT;
    }

    return EXEC_DEFAULT;
}

// Координаты анимации выстрела личей.
_LHF_(LoHook_Coords_LichCast)
{
    NoteNativeSplash(AreaShotType::DEATH, reinterpret_cast<H3LoadedDef *>(c->ebx));
    if (!areaShotEnabled)
        return EXEC_DEFAULT;
    // Стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);

    // The splash center is the clicked hex, including an occupied rear hex.
    if (stack->info.fireballAttack && stack->battlefieldDestination >= 0 && stack->battlefieldDestination < 187)
    {
        // Целевой гекс.
        H3CombatSquare *tar_hex = &P_CombatManager->squares[stack->battlefieldDestination];

        // Def анимации.
        H3LoadedDef *def = reinterpret_cast<H3LoadedDef *>(c->ebx);

        // X-координата.
        IntAt(c->ebp - 0x20) = tar_hex->x - def->widthDEF / 2;

        // Y-координата.
        c->ecx = tar_hex->y - def->heightDEF / 2 - 37; // Центр гекса вместо низа

        // Пропускаем стандартное взятие координат.
        c->return_address = 0x43FBDB;

        return NO_EXEC_DEFAULT;
    }

    return EXEC_DEFAULT;
}

// Typed AI selection and damage dispatch are in AreaShotTypes.cpp.
int AreaShotDlg_SelectHex(int hex_ix, bool updateHint = true);
void ClearHoverShade(H3CombatManager *manager);

// Магоги не задевают иммунных к огню: выстрел.
_LHF_(LoHook_Magog_FireImmun_Shot)
{
    if (!areaShotEnabled)
        return EXEC_DEFAULT;
    // Атакующий стек.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    // Целевой стек.
    H3CombatCreature *target = reinterpret_cast<H3CombatCreature *>(c->eax);

    // Магоги не задевают краями иммунных к огню, кроме среднего гекса.
    if (c->edi != 6 && target && target->info.fireImmunity &&
        GetAreaShotType(stack) == AreaShotType::FIRE) // !CanDealAreaDamage(target, AreaShotType::FIRE))
    {
        c->return_address = 0x43F985;
        return NO_EXEC_DEFAULT;
    }
    return EXEC_DEFAULT;
}

void ClearAreaShotHighlights(H3CombatManager *manager = P_CombatManager->Get())
{
    if (!manager)
        return;
    for (int side = ATTACKER; side <= DEFENDER; ++side)
        for (int i = 0; i < manager->heroMonCount[side]; ++i)
        {
            H3CombatCreature *stack = &manager->stacks[side][i];
            if (stack->numberAlive > 0)
                THISCALL_2(BOOL8, 0x43ED00, stack, false);
        }
    MemZero(manager->massSpellTarget, sizeof(manager->massSpellTarget));
    AreaShotDlg_LastSelectedHexIx = -1;
}

int AreaShotDlg_CanCastAtHex(int hex_ix)
{
    // 100FCFC0

    if (AreaShotDlg_Attacker && hex_ix >= 0 && hex_ix < 187 && hex_ix % 17 != 0 && hex_ix % 17 != 16 &&
        hex_ix != AreaShotDlg_Attacker->position &&
        (!AreaShotDlg_Attacker->info.doubleWide || hex_ix != AreaShotDlg_Attacker->GetSecondSquare()) &&
        (AreaShotDlg_Has_Bow_S ||
         (!HexesAreNear(P_CombatManager->Get(), AreaShotDlg_Attacker->position, hex_ix) &&
          (!(AreaShotDlg_Attacker->info.doubleWide) ||
           !HexesAreNear(P_CombatManager->Get(), AreaShotDlg_Attacker->GetSecondSquare(), hex_ix)))))
    {
        return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------
// ERM hint hook for the target picker (added in this fork).
// While the picker is open the battle's own OnBattleMouseHint (MM0) trigger does not run, so a
// mod's custom hints never appear there. Each hover fires !?FU(OnAreaShotHint) instead:
//   x1 shooter stack (0..41)      x2 hovered hex (0..186)       x3 stack on that hex, -1 = none
//   x4 1 = can shoot there        x5 type: 1 fire, 2 death cloud, 3 physical
//   x6 hex distance from shooter  x7 1 = half damage (long range or wall: broken arrow cursor)
// The script replaces the hint with !!SN:W^aimedShotHint^/^text^; or !!SN:W^aimedShotHint^/z33;
// Leaving it empty keeps the plugin's own hint. The variable is cleared when the hovered hex changes,
// before the damage estimate, so OnStackToStackDamage (x9 = 1, estimate) may set it as well.
// ---------------------------------------------------------------------------------------------
constexpr LPCSTR ERM_HINT_EVENT = "OnAreaShotHint";
constexpr LPCSTR ERM_HINT_VAR = "aimedShotHint";
constexpr size_t HINT_TEXT_LIMIT = 511;

void ResetErmHint()
{
    if (Era::SetAssocVarStrValue)
        Era::SetAssocVarStrValue(ERM_HINT_VAR, "");
}

// ERA 3.9.11 and older do not give plugins AllocErmFunc (3.9.12+) and CreatePlugin (3.9.16+), so the
// function is not looked up that way. Since 2017 ERA stores the ID of every named ERM function in a
// named variable of the same name, and ExecErmCmd exists in every ERA 3.7+, so the function is found by
// that variable and called with FU<id>:P..., which works on old and new ERA alike.
void ApplyErmHint(int hex, H3CombatCreature *target, bool canShoot, bool halfDamage)
{
    if (!AreaShotDlg_Attacker || !Era::ExecErmCmd || !Era::GetAssocVarIntValue || !Era::GetAssocVarStrValue)
        return;

    // ERM commands may use the game's text buffer, so keep the default hint aside.
    char defaultHint[HINT_TEXT_LIMIT + 1];
    strncpy(defaultHint, h3_TextBuffer, HINT_TEXT_LIMIT);
    defaultHint[HINT_TEXT_LIMIT] = '\0';

    const int funcId = Era::GetAssocVarIntValue(ERM_HINT_EVENT);
    if (funcId > 0)
    {
        const int distance = hex >= 0 && hex < 187 ? HexesDist(AreaShotDlg_Attacker->position, hex) : -1;
        char command[160];
        sprintf(command, "FU%d:P%d/%d/%d/%d/%d/%d/%d;", funcId, AreaShotDlg_Attacker->Index(), hex,
                target ? target->Index() : -1, canShoot ? 1 : 0,
                static_cast<INT>(GetAreaShotType(AreaShotDlg_Attacker)), distance, halfDamage ? 1 : 0);
        Era::ExecErmCmd(command);
    }

    Era::era_str text = Era::GetAssocVarStrValue(ERM_HINT_VAR);
    const bool replaced = text && text[0];
    strncpy(h3_TextBuffer, replaced ? text : defaultHint, HINT_TEXT_LIMIT);
    h3_TextBuffer[HINT_TEXT_LIMIT] = '\0';
    if (text && Era::MemFree)
        Era::MemFree(text);
    if (Era::SetAssocVarStrValue)
        Era::SetAssocVarStrValue(ERM_HINT_VAR, "");
}

// Half damage for a shot at this hex: castle walls (0x4670F0) or range (0x4671E0), as the game's own shooting
// cursor shows it with the broken arrow. An empty hex is measured with a blank stand-in standing on it, so every
// mod's hook on 0x4671E0 (no range penalty abilities) still answers for the shooter.
bool HalfDamageAt(H3CombatManager *manager, H3CombatCreature *shooter, int hex)
{
    if (!manager || !shooter || hex < 0 || hex >= 187)
        return false;
    if (THISCALL_4(bool, 0x4670F0, manager, shooter, shooter->position, hex))
        return true;
    H3CombatCreature *target = manager->squares[hex].GetCreature();
    if (target && target->numberAlive > 0)
        return THISCALL_3(bool, 0x4671E0, manager, shooter, target);
    alignas(8) static BYTE blank[sizeof(H3CombatCreature)];
    memset(blank, 0, sizeof(blank));
    H3CombatCreature *standIn = reinterpret_cast<H3CombatCreature *>(blank);
    standIn->position = hex;
    standIn->side = 1 - shooter->side;
    standIn->sideIndex = 20;
    standIn->type = 0; // the penalty lists look at the shooter's type only
    return THISCALL_3(bool, 0x4671E0, manager, shooter, standIn);
}

// Выбора гекса при выборе цели для площадного выстрела.
int AreaShotDlg_SelectHex(int hex_ix, bool updateHint)
{
    AreaShotDlg_LastHoveredHexIx = hex_ix;
    // Результирующий целевой гекс.
    int res_hex = AreaShotDlg_CanCastAtHex(hex_ix) ? hex_ix : -1;
    // Тип стрелка
    const AreaShotType shotType = GetAreaShotType(AreaShotDlg_Attacker);

    //// Для луча джагернаутов - доп проверки - 100FC728
    // if (shooterType == 184 || shooterType == 185)
    //{
    //     //hex_ix = sub_100FE2E0(AreaShotDlg_Attacker, hex_ix); // см функцию по адресу
    // }

    // Leaving the battlefield clears its footprint without replacing UI hints.
    if (updateHint)
    {
        ResetErmHint();
        // Можно колдовать сюда.
        if (AreaShotDlg_CanCastAtHex(hex_ix))
        {
            // Атакующий герой.
            // H3Hero* att_hero = P_CombatManager->hero[AreaShotDlg_Attacker->GetSide()];

            // Целевой стек.
            H3CombatCreature *tar_stack = P_CombatManager->squares[hex_ix].GetCreature();

            //// Для луча джагернаутов - 100FC773
            // if (shooterType == 184 || shooterType == 185)
            //{

            //}

            // The ordinary shooting cursors: the arrow, or the broken arrow when the shot does half damage
            // (range or castle walls), so the penalty shows before shooting.
            const bool halfDamage = HalfDamageAt(P_CombatManager->Get(), AreaShotDlg_Attacker, hex_ix);
            P_MouseManager->SetCursor(halfDamage ? CURSOR_SHOOT_HALF : CURSOR_SHOOT, 2);

            // Нет целевого стека (или джагернаут).
            if (!tar_stack) // || (shooterType == 182 || shooterType == 183) && *(_BYTE
                            // *)(*H3CombatCreature::GetExt(tar_stack) + 65) )
            {
                const char *desc = ReadTextOrDefault(DESC_FORMAT_NAME_JSON_KEY_FORMAT, "Select a target hex.");
                strcpy(h3_TextBuffer, desc);
            }
            // Есть целевой стек.
            else
            {
                char *tar_name = GetCreatureName(tar_stack->type, tar_stack->numberAlive);

                // Damage estimate for this target. This fork runs it even with the extra-info option off:
                // like the battle's own hint, it fires OnStackToStackDamage (x7 = 1 ranged, x9 = 1 estimate),
                // so ERM hint systems built on that trigger get fresh values for the picker too.
                bool shoot = true;
                H3String str;
                // Дистанция между стрелком и целью.
                int distance = HexesDist(AreaShotDlg_Attacker->position, tar_stack->position);
                // Получаем лог-строку про урон
                H3String *logDmg =
                    FASTCALL_5(H3String *, 0x492F50, &str, AreaShotDlg_Attacker, tar_stack, shoot, distance);

                // Включена доп. информация.
                if (DwordAt(0x698818))
                {
                    // Получаем текст лога.
                    const char *desc =
                        ReadTextOrDefault(DESC_ON_TARGET_FORMAT_NAME_JSON_KEY_FORMAT, "%s: %d shots, damage %s");
                    sprintf(h3_TextBuffer, desc, tar_name, AreaShotDlg_Attacker->info.numberShots, logDmg->String());

                    // 100FC984
                    // if (AreaShotDlg_Attacker->type == eCreature::MAGOG)
                    //{
                    //    sprintf(h3_TextBuffer, desc, tar_name, AreaShotDlg_Attacker->creature.shots,
                    //    logDmg->String());
                    //}
                    // else
                    //{
                    //    sprintf(h3_TextBuffer, desc, tar_name, AreaShotDlg_Attacker->creature.shots,
                    //    logDmg->String());
                    //}
                }
                // Не включена доп. информация.
                else
                {
                    const char *desc = ReadTextOrDefault(OFF_DESC_ON_TARGET_FORMAT_NAME_JSON_KEY_FORMAT, "%s");
                    sprintf(h3_TextBuffer, desc, tar_name);
                    // if (AreaShotDlg_Attacker->type == eCreature::MAGOG)
                    //{
                    //     sprintf(h3_TextBuffer, misk_text[11], tar_name);
                    // }
                    // else
                    //{
                    //     sprintf(h3_TextBuffer, misk_text[17], tar_name);
                    // }
                }
            }

            // Let ERM replace the hint (OnAreaShotHint), then show it.
            ApplyErmHint(hex_ix, tar_stack, true, halfDamage);

            // Отправляем сообщение в лог.
            THISCALL_4(void, 0x4729D0, P_CombatManager->dlg, h3_TextBuffer, 0, true);
        }
        // Нельзя колдовать сюда.
        else
        {
            // Курсор - недоступное действие.
            P_MouseManager->SetCursor(0, 2);

            // Сообщение в лог.
            const char *desc = ReadTextOrDefault(CANNOT_SHOOT_HINT_FORMAT_NAME_JSON_KEY_FORMAT,
                                                 "This stack cannot fire at that target.");
            strcpy(h3_TextBuffer, desc);

            // if (AreaShotDlg_Attacker->type == eCreature::MAGOG)
            //{
            //     strcpy(h3_TextBuffer, misk_text[9]);
            // }
            // else
            //{
            //     strcpy(h3_TextBuffer, misk_text[15]);
            // }

            H3CombatCreature *hovered =
                hex_ix >= 0 && hex_ix < 187 ? P_CombatManager->squares[hex_ix].GetCreature() : nullptr;
            ApplyErmHint(hex_ix, hovered, false, false);
            THISCALL_4(void, 0x4729D0, P_CombatManager->dlg, h3_TextBuffer, 0, true);

            // Результирующий гекс - пустой.
            res_hex = -1;
        }
    }
    // Меняем выделенность стеков.

    // Строим список задетых стеков.
    H3Vector<H3CombatCreature *> sel_stacks;

    if (AreaShotDlg_CanCastAtHex(hex_ix))
    {
        //// Для луча джагернаутов - доп проверки
        // if (shooterType == 184 || shooterType == 185)
        //{
        //     sub_10100490(AreaShotDlg_Attacker, hex_ix, P_CombatManager->Get()); // см функцию по адресу
        // }
        // else
        //{
        THISCALL_5(void, 0x5A4A00, P_CombatManager->Get(), hex_ix, 1, true, &sel_stacks);
        //}
    }

    // Нужно ли что-то перерисовывать.
    int need_redraw = false;

    // Отмечаем стеки, которые надо выделить.
    for (int side = ATTACKER; side <= DEFENDER; side++)
    {
        for (int i = 0; i < P_CombatManager->heroMonCount[side]; i++)
        {
            // Текущий стек.
            H3CombatCreature *curr_stack = &P_CombatManager->stacks[side][i];

            if (curr_stack->numberAlive > 0)
            {
                const bool inArea = std::find(sel_stacks.begin(), sel_stacks.end(), curr_stack) != sel_stacks.end();
                const bool atCenter = curr_stack->position == hex_ix ||
                                      (curr_stack->info.doubleWide && curr_stack->GetSecondSquare() == hex_ix);
                const bool affected = res_hex >= 0 && inArea && (atCenter || CanDealAreaDamage(curr_stack, shotType));
                if (affected)
                {
                    if (THISCALL_2(BOOL8, 0x43ED00, curr_stack, true))
                    {
                        // Нужна перерисовка.
                        need_redraw = true;
                    }
                }
                else
                {
                    if (THISCALL_2(BOOL8, 0x43ED00, curr_stack, false))
                    {
                        // Нужна перерисовка.
                        need_redraw = true;
                    }
                }
            }
        }
    }

    // Выделяем гексы.
    if (DwordAt(0x698810))
    {
        // Строим список задетых гексов.
        H3Vector<int> sel_hexes;

        if (AreaShotDlg_CanCastAtHex(hex_ix))
        {
            // 100FCDE8
            // if (shooterType == 184 || shooterType == 185)
            //{

            //}
            // else
            //{
            THISCALL_5(void, 0x5A4480, P_CombatManager->Get(), hex_ix, 1, true, &sel_hexes);
            //}
        }

        // Убираем иммунных существ из выделения.
        for (INT i = static_cast<INT>(sel_hexes.Size()) - 1; i >= 0; --i)
        {
            // Гекс корректен.
            if (sel_hexes[i] >= 0 && sel_hexes[i] < 187)
            {
                // Стек на гексе.
                H3CombatCreature *stack = P_CombatManager->squares[sel_hexes[i]].GetCreature();

                // Не выделяем гекс с иммунным стеком.
                if (stack && !stack->highlightContour)
                {
                    // Указатель на текущий элемент списка.
                    // int* p = &sel_hexes[i];

                    //// Удаляем элемент из списка.
                    // while (p < sel_hexes.EndData - 1)
                    //{
                    //     *p = *(p + 1);
                    //     p++;
                    // }
                    // sel_hexes.EndData--;

                    // continue;
                    sel_hexes.Remove(i);
                }
            }
        }

        // The native hover layer restores its previous footprint before drawing
        // this one. Leave movement shading and its cached background untouched.
        THISCALL_4(void, 0x493A20, P_CombatManager->Get(), res_hex, &sel_hexes, true);
    }

    // Убираем текущее выделение стеков.
    MemZero(P_CombatManager->massSpellTarget, sizeof(P_CombatManager->massSpellTarget));

    // 0x493A20 already restores the previous shade, draws creatures and flips
    // the affected region. Do not draw all creatures a second time over it.
    // With mouse shading disabled, only contour changes need a normal redraw.
    if (need_redraw && !DwordAt(0x698810))
        P_CombatManager->Refresh();

    return res_hex;
}

bool HasAbility(const H3CombatCreature *stack)
{
    return areaShotEnabled && stack && stack->numberAlive > 0 && stack->info.fireballAttack &&
           GetAreaShotType(stack) != AreaShotType::NONE;
}

bool IsAvailable(const H3CombatCreature *stack)
{
    return areaShotEnabled && stack && stack->numberAlive > 0 && stack->info.fireballAttack &&
           GetAreaShotType(stack) != AreaShotType::NONE && ActionSwitcher::CanShootNormally(stack);
}

void ClearHoverShade(H3CombatManager *manager)
{
    if (DwordAt(0x698810))
    {
        H3Vector<INT> empty;
        THISCALL_4(void, 0x493A20, manager, -1, &empty, true);
    }
}

void ResetTargeting(H3CombatManager *manager)
{
    if (!AreaShotDlg_Attacker)
        return;
    if (manager)
    {
        ClearAreaShotHighlights(manager);
        ClearHoverShade(manager);
    }
    AreaShotDlg_Attacker = nullptr;
    AreaShotDlg_Has_Bow_S = false;
    AreaShotDlg_LastSelectedHexIx = -1;
    AreaShotDlg_LastHoveredHexIx = -2;
}

void SetEnabled(bool enabled)
{
    areaShotEnabled = enabled;
    if (!enabled)
    {
        ResetTargeting(P_CombatManager->Get());
        ShotType = ST_USUAL;
    }
}

// ---------------------------------------------------------------------------------------------
// The area shot mode (no target picker window any more): while the stack's mode is "area shot", the plugin's
// combat procedure sends the mouse here. On the battlefield the hit area is highlighted and the shooting cursor
// shows; the bottom bar works as always (the action button and its list, spells, wait, defend...).
// ---------------------------------------------------------------------------------------------
namespace
{
bool Prepare(H3CombatManager *manager)
{
    H3CombatCreature *stack = manager ? manager->activeStack : nullptr;
    if (!stack || !IsAvailable(stack))
        return false;
    if (AreaShotDlg_Attacker != stack)
    {
        ResetTargeting(manager);
        AreaShotDlg_Attacker = stack;
        const H3Hero *hero = stack->GetOwner();
        AreaShotDlg_Has_Bow_S = hero && hero->WearsArtifact(eArtifact::BOW_OF_THE_SHARPSHOOTER);
        AreaShotDlg_LastSelectedHexIx = -1;
        AreaShotDlg_LastHoveredHexIx = -2;
    }
    return true;
}

// The input queue's next message is another mouse move: skip this one (as the picker did, against lag).
bool AnotherMoveQueued()
{
    H3Msg next;
    H3Msg *peeked = THISCALL_2(H3Msg *, 0x4EC710, *reinterpret_cast<H3InputManager **>(0x699530), &next);
    return peeked && peeked->command == eMsgCommand::MOUSE_OVER;
}
} // namespace

void Hover(H3CombatManager *manager, INT hex, bool force)
{
    if (!Prepare(manager))
        return;
    if (AreaShotDlg_LastHoveredHexIx == -2)
        THISCALL_2(void, 0x477740, manager, 0); // the game's own highlight of the stack under the mouse off
    // The game's mouse handling ran first (its text, WoG's !?MM0); when it wrote its text again, the area shot's
    // text, cursor and highlight are redone for the same hex.
    if (force && hex == AreaShotDlg_LastHoveredHexIx)
        AreaShotDlg_LastHoveredHexIx = -1;
    if (hex == AreaShotDlg_LastHoveredHexIx || AnotherMoveQueued())
    {
        // Same hex: the cursor may have been changed on the way (bottom bar and back).
        if (hex == AreaShotDlg_LastHoveredHexIx)
            P_MouseManager->SetCursor(AreaShotDlg_LastSelectedHexIx >= 0
                                          ? (HalfDamageAt(manager, AreaShotDlg_Attacker, hex) ? CURSOR_SHOOT_HALF
                                                                                              : CURSOR_SHOOT)
                                          : CURSOR_FORBIDDEN,
                                      2);
        return;
    }
    AreaShotDlg_LastSelectedHexIx = AreaShotDlg_SelectHex(hex);
}

void Leave(H3CombatManager *manager)
{
    if (!AreaShotDlg_Attacker || AreaShotDlg_LastHoveredHexIx == -2)
        return;
    // Hex -1 without a hint: stack outlines and the hover shade off.
    AreaShotDlg_SelectHex(-1, false);
    AreaShotDlg_LastHoveredHexIx = -2;
    AreaShotDlg_LastSelectedHexIx = -1;
    (void)manager;
}

bool Fire(H3CombatManager *manager, INT hex)
{
    if (!Prepare(manager) || manager->action != eCombatAction::CANCEL)
        return false;
    H3CombatCreature *stack = manager->activeStack;
    if (!AreaShotDlg_CanCastAtHex(hex) || !CanShoot(stack, 0))
    {
        AreaShotDlg_LastSelectedHexIx = AreaShotDlg_SelectHex(hex); // the "cannot shoot there" hint again
        return false;
    }
    ResetTargeting(manager);
    // The native SHOOT command with the clicked hex, also what the other computer of a network battle gets.
    H3CombatCreature *target = manager->squares[hex].GetCreature();
    stack->_f_10 = target ? target->side : -1;
    stack->_f_14 = target ? target->sideIndex : -1;
    stack->battlefieldDestination = hex;
    manager->action = eCombatAction::SHOOT;
    manager->actionTarget = hex;
    manager->actionParameter = manager->actionParameter2 = -1;
    manager->doNotDrawShade = FALSE;
    return true;
}

//// Тип текущего диалога стека (0 - обычный, 1 - сказочный дракон, 2 - магоги, 3 - личи).
// int curr_cr_dlg_type;
//
//// Площадный выстрел по кнопке в окне стека.
//_LHF_(LoHook_AreaShot_Button)
//{
//    // Магоги, личи.
//    if (curr_cr_dlg_type == 2 || curr_cr_dlg_type == 3)
//    {
//        // Ходит игрок за этим компьютером.
//        if (P_CombatManager->Field<_bool32_>(78516))
//        {
//            AreaShotDlg(P_CombatManager->Get(),
//            &P_CombatManager->stacks[P_CombatManager->currentMonSide][P_CombatManager->currentMonIndex]);
//        }
//
//        // Пропускаем стандартную обработку.
//        c->return_address = 0x468546;
//
//        return NO_EXEC_DEFAULT;
//    }
//    else
//    {
//        return EXEC_DEFAULT;
//    }
//}

//// ПКМ по кнопке активации способности.
//_LHF_(LoHook_ViewArmy_ActButtonRcl)
//{
//    // Кнопка активации способности.
//    if (c->esi == 15)
//    {
//        // Сказочный дракон.
//        if (curr_cr_dlg_type == 1)
//        {
//            c->esi = (_ptr_)misk_text[19]; // "Выбрать цель заклинания"
//        }
//        // Магог.
//        else if (curr_cr_dlg_type == 2)
//        {
//            c->esi = (_ptr_)misk_text[20]; // "Выбрать цель огненного шара"
//        }
//        // Лич.
//        else
//        {
//            c->esi = (_ptr_)misk_text[21]; // "Выбрать цель облака смерти"
//        }
//
//        // Пропускаем стандартную обработку.
//        c->return_address = 0x5F4CA0;
//
//        return NO_EXEC_DEFAULT;
//    }
//    else
//    {
//        return EXEC_DEFAULT;
//    }
//}

//// Наведение на кнопку активации способности.
// int __stdcall LoHook_ViewArmy_ActButtonCursor(LoHook* h, HookContext* c)
//{
//     // Кнопка активации способности.
//     if (c->eax == 15)
//     {
//         // Сказочный дракон.
//         if (curr_cr_dlg_type == 1)
//         {
//             c->edi = (_ptr_)misk_text[19]; // "Выбрать цель заклинания"
//         }
//         // Магог.
//         else if (curr_cr_dlg_type == 2)
//         {
//             c->edi = (_ptr_)misk_text[20]; // "Выбрать цель огненного шара"
//         }
//         // Лич.
//         else
//         {
//             c->edi = (_ptr_)misk_text[21]; // "Выбрать цель облака смерти"
//         }
//
//         // Пропускаем стандартную обработку.
//         c->return_address = 0x5F5336;
//
//         return NO_EXEC_DEFAULT;
//     }
//     else
//     {
//         return EXEC_DEFAULT;
//     }
// }

// Подменяем стек на элемент замка или гекс в функции отрисовки выстрела.
int __stdcall Hook_OnShotDrawEnemyPosGet(LoHook *h, HookContext *c)
{
    if (!areaShotEnabled)
        return EXEC_DEFAULT;

    H3CombatSquare *hex = *reinterpret_cast<H3CombatSquare **>(c->ebp + 0x8);

    if (ShotType == ST_WALL)
    {
        // TODO: тут нужна другая структура! hex подставлен с подходящими оффсетами наобум
        // H3ValidCatapultTargets

        H3CombatSquare *hex = *reinterpret_cast<H3CombatSquare **>(c->ebp + 0x8);

        // Берём координаты атакуемого элемента.
        IntAt(c->ebp - 0x14) = hex->left;

        c->edi = hex->top;
        IntAt(c->ebp - 0x34) = hex->top;

        // Пропускаем стандартный расчёт.
        c->return_address = 0x43F06F;

        // Восстанавливаем затёртую команду.
        c->ecx = (int)P_CombatManager->Get();

        return NO_EXEC_DEFAULT;
    }
    else if (ShotType == ST_HEX)
    {
        // Атакуемый гекс.
        H3CombatSquare *hex = *reinterpret_cast<H3CombatSquare **>(c->ebp + 0x8);
        // Берём координаты атакуемого гекса.
        IntAt(c->ebp - 0x14) = hex->x;
        c->edi = hex->y - 37;               // Центр гекса вместо низа
        IntAt(c->ebp - 0x34) = hex->y - 37; // Центр гекса вместо низа

        // Пропускаем стандартный расчёт.
        c->return_address = 0x43F06F;

        // Восстанавливаем затёртую команду.
        c->ecx = (int)P_CombatManager->Get();

        return NO_EXEC_DEFAULT;
    }
    else
    {
        return EXEC_DEFAULT;
    }
}

// Подменяем стек на элемент замка или гекс в функции отрисовки магического выстрела (вертикаль).
int __stdcall Hook_OnMagicShotDrawEnemy_Y_PosGet(HiHook *h, DWORD *Tar)
{
    if (!areaShotEnabled)
        return THISCALL_1(int, h->GetDefaultFunc(), Tar);

    if (ShotType == ST_WALL)
    {
        // TODO: тут нужна другая структура! hex подставлен с подходящими оффсетами наобум
        // H3ValidCatapultTargets

        // Берём координаты атакуемого элемента.
        return ((H3CombatSquare *)Tar)->top;
    }
    else if (ShotType == ST_HEX)
    {
        // Берём координаты атакуемого гекса.
        return ((H3CombatSquare *)Tar)->y;
    }
    else
    {
        return THISCALL_1(int, h->GetDefaultFunc(), Tar);
    }
}

// Подменяем стек на элемент замка или гекс в функции отрисовки магического выстрела (горизонталь).
int __stdcall Hook_OnMagicShotDrawEnemy_X_PosGet(HiHook *h, DWORD *Tar)
{
    if (!areaShotEnabled)
        return THISCALL_1(int, h->GetDefaultFunc(), Tar);
    if (ShotType == ST_WALL)
    {
        // TODO: тут нужна другая структура! hex подставлен с подходящими оффсетами наобум
        // H3ValidCatapultTargets

        // Берём координаты атакуемого элемента.
        return ((H3CombatSquare *)Tar)->left;
    }
    else if (ShotType == ST_HEX)
    {
        // Берём координаты атакуемого гекса.
        return ((H3CombatSquare *)Tar)->x;
    }
    else
    {
        return THISCALL_1(int, h->GetDefaultFunc(), Tar);
    }
}

void Install(PatcherInstance *patcher)
{
    static bool installed = false;
    if (installed || !patcher)
        return;
    installed = true;

    // Show the area attack hint when an eligible stack's turn begins.
    patcher->WriteLoHook(0x4650D0, LoHook_PrepareAction_LichMagogCast);

    // Allow area shots to target empty hexes and creature stacks.
    patcher->WriteLoHook(0x4457CE, LoHook_MakeAttack_LichMagogCast);
    patcher->WriteLoHook(0x43FE97, LoHook_Shot_LichMagogCast_Allow);

    // Prevent the double-shot code from consuming a second shot.
    patcher->WriteLoHook(0x43FF8B, LoHook_DoubleShot_LichMagogCast);
    patcher->WriteLoHook(0x43FFA3, LoHook_DoubleShot_LichMagogCast);

    // Redirect projectile and animation coordinates to the selected hex.
    patcher->WriteHiHook(0x43F6FC, CALL_, EXTENDED_, THISCALL_, HiHook_Shot_DrawBullet_ToHex);
    patcher->WriteLoHook(0x43F789, LoHook_Coords_MagogCast);
    patcher->WriteLoHook(0x43FB75, LoHook_Coords_LichCast);
    // The explosion itself on the hex's centre (see HiHook_DrawSpellEffect), and the plugin's own one when the game
    // drew none. Only when the shot function really calls the routine at the expected address.
    // Both start as functions do ("push ebp", or a jump: another plugin's hook there first). Both hooks or neither:
    // the shot hook is what turns the placement off after every shot.
    placementHooked = false;
    if (ShotCallsDrawSpellEffect() && (ByteAt(RANGE_ATTACK) == 0x55 || ByteAt(RANGE_ATTACK) == 0xE9) &&
        (ByteAt(DRAW_SPELL_EFFECT) == 0x55 || ByteAt(DRAW_SPELL_EFFECT) == 0xE9))
    {
        HiHook *shotHook = patcher->WriteHiHook(RANGE_ATTACK, SPLICE_, THISCALL_, HiHook_RangeAttack);
        if (shotHook)
        {
            if (patcher->WriteHiHook(DRAW_SPELL_EFFECT, SPLICE_, THISCALL_, HiHook_DrawSpellEffect))
                placementHooked = true;
            else
                shotHook->Undo(); // without the drawing hook the shot hook has nothing to do
        }
    }

    // Keep the return animation when a shot deals no damage.
    patcher->WriteCodePatch(0x43F997, (char *)"0F 8E ~d", 0x43FA05);
    patcher->WriteCodePatch(0x43FD91, (char *)"7E 6E");

    // AI target selection and fire-immunity handling.
    InstallTypes(patcher);
    patcher->WriteLoHook(0x43F8E7, LoHook_Magog_FireImmun_Shot);

    // G, ALT and the list select the area shot mode; the combat procedure sends the mouse to Hover / Fire.

    // Draw projectile impacts at a wall or a battlefield hex.
    patcher->WriteLoHook(0x43F016, Hook_OnShotDrawEnemyPosGet);
    patcher->WriteHiHook(0x5A0111, CALL_, EXTENDED_, THISCALL_, Hook_OnMagicShotDrawEnemy_Y_PosGet);
    patcher->WriteHiHook(0x5A0119, CALL_, EXTENDED_, THISCALL_, Hook_OnMagicShotDrawEnemy_X_PosGet);
}

} // namespace aoe
} // namespace switcher
