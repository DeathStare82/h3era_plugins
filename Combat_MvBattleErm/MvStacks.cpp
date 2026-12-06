// Stacks: instant removal from the battlefield, which way a stack looks.
#include "MvCore.h"

namespace mvb
{
namespace
{
void ClearSquare(H3CombatManager *combat, INT32 hex, const H3CombatCreature *stack)
{
    if (hex < 0 || hex >= HEXES)
        return;
    H3CombatSquare &square = Square(combat, hex);
    if (square.stackSide == INT8(Field<INT32>(stack, st::SIDE)) &&
        square.stackIndex == INT8(Field<INT32>(stack, st::INDEX)))
    {
        // What 0x4669E0 does for a faded-out clone, without the fade (0x603380).
        square.stackSide = -1;
        square.stackIndex = -1;
    }
}

void RemoveNow(H3CombatManager *combat, H3CombatCreature *stack)
{
    const INT32 side = Field<INT32>(stack, st::SIDE);
    const INT32 index = Field<INT32>(stack, st::INDEX);
    const INT32 first = Field<INT32>(stack, st::POSITION);
    const INT32 second = SecondHex(stack);
    UINT &flags = Field<UINT>(stack, st::FLAGS);
    const UINT originalFlags = flags;

    Field<INT32>(stack, st::COUNT) = 0;
    if (index < 20)
    {
        // 0x443E40 is the game's "stack leaves the battlefield": it unbinds, removes the spells, sets the dead flag.
        // With the clone flag it leaves no corpse and only marks the stack for the slow fade (0x13438), which is
        // cleared again here, so nothing fades.
        flags |= flag::CLONE;
        THISCALL_2(void, fn::STACK_REMOVE, stack, 0);
        flags = (flags & ~flag::CLONE) | (originalFlags & flag::CLONE) | flag::DEAD;
        Field<UINT8>(combat, cm::FADE_REMOVE + side * 20 + index) = 0;
        bool otherFades = false;
        for (INT32 i = 0; i < 40; ++i)
            otherFades = otherFades || Field<UINT8>(combat, cm::FADE_REMOVE + i) != 0;
        if (!otherFades)
            Field<UINT8>(combat, cm::FADE_PENDING) = 0;
    }
    else
    {
        flags |= flag::DEAD; // slot 20 has no place in the fade table; only take it off the field
    }
    Field<UINT8>(stack, 0x00) = 0;    // "animate me" request used by 0x468570
    Field<UINT8>(stack, 0x03) = 0xFF; // group chosen by 0x468570
    Field<UINT8>(stack, 0xE9) = 0;    // took losses: would make 0x468570 animate it
    Field<UINT8>(stack, 0xEA) = 0;    // is dying
    Field<UINT8>(stack, st::MAGIC_TARGET) = 0;
    ClearSquare(combat, first, stack);
    if (second != first)
        ClearSquare(combat, second, stack);
}

// !!FU(MVB_RemoveStack):P(count)/(stack1)/.../(stack15);   no death animation, no corpse, no fade.
//   The count comes first because ERM passes 0 for parameters left out, and 0 is a real stack.
void __stdcall OnRemoveStack(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    bool removed = false;
    const INT32 count = Era::x[1] < 0 ? 0 : (Era::x[1] > 15 ? 15 : Era::x[1]);
    for (INT32 i = 0; i < count; ++i)
    {
        if (H3CombatCreature *stack = LiveStack(combat, Era::x[2 + i]))
        {
            RemoveNow(combat, stack);
            removed = true;
        }
    }
    if (removed && CanAnimate(combat))
        Redraw(combat, 1, 1, 0, 0, 1, 0);
}

// !!FU(MVB_GetFacing):P(stack)/?(looks right)/?(second hex)/?(normal facing);
//   looks right: 1 = right (not mirrored), 0 = left (mirrored), -1 = no such stack
//   second hex: the other hex of a 2-hex stack (the stack's own hex for 1-hex stacks)
//   normal facing: 1 for side 0, 0 for side 1 (to see whether the stack is turned around now)
void __stdcall OnGetFacing(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const H3CombatCreature *stack = LiveStack(combat, Era::x[1]);
    if (!stack)
    {
        Era::x[2] = -1;
        Era::x[3] = -1;
        Era::x[4] = -1;
        return;
    }
    Era::x[2] = Field<INT32>(stack, st::FACING) ? 1 : 0;
    Era::x[3] = SecondHex(stack);
    Era::x[4] = Field<INT32>(stack, st::SIDE) == 0 ? 1 : 0;
}

// !!FU(MVB_SetFacing):P(stack)/(looks right 0/1)/(animate 0/1);   turns the stack like the game does in melee
void __stdcall OnSetFacing(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    H3CombatCreature *stack = LiveStack(combat, Era::x[1]);
    if (!stack)
        return;
    const INT32 wanted = Era::x[2] ? 1 : 0;
    if ((Field<INT32>(stack, st::FACING) ? 1 : 0) == wanted)
        return;
    const bool animate = Era::x[3] != 0 && CanAnimate(combat);
    // 0x441A9E: the attack code turns a defender with these two calls. 0x446440 also moves the stack's hex
    // for 2-hex creatures, so it keeps standing on the same two hexes.
    THISCALL_1(void, fn::STACK_PREPARE_TURN, stack);
    THISCALL_2(void, fn::STACK_TURN, stack, animate ? 1 : 0);
    if (!animate && CanAnimate(combat))
        Redraw(combat, 1, 1, 0, 0, 1, 0);
}
} // namespace

void RegisterStackFunctions()
{
    Era::RegisterHandler(OnRemoveStack, "MVB_RemoveStack");
    Era::RegisterHandler(OnGetFacing, "MVB_GetFacing");
    Era::RegisterHandler(OnSetFacing, "MVB_SetFacing");
}
} // namespace mvb
