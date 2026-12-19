#pragma once
#include "framework.h"

namespace spell_effects
{
// Reads Lang/spell_effects.json and hooks the battle animations it changes: Ice Bolt (Cold Ray), Disrupting Ray,
// Lightning Bolt, Death Ripple, clones and good luck.
void Install(PatcherInstance *patcher);
} // namespace spell_effects
