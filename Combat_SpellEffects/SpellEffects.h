#pragma once
#include "framework.h"

namespace spell_effects
{
// Reads Lang/spell_effects.json and hooks the battle animations it changes: Ice Bolt (Cold Ray), Disrupting Ray,
// Lightning Bolt, Death Ripple, clones and good luck.
void Install(PatcherInstance *patcher);

// ERM functions for the battle animation table (AnimTable.cpp): SE_GetAnimDef, SE_SetAnimDef, SE_SetAnimType,
// SE_ResetAnimDef, SE_GetAnimCount.
void RegisterErmFunctions();

// ERM functions for the plugin's pictures on demand (SpellEffects.cpp): SE_PlayRainbow, SE_PlayRay.
void RegisterPlayFunctions();
} // namespace spell_effects
