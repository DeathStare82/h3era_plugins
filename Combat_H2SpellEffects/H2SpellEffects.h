#pragma once
#include "framework.h"

namespace h2_spell_effects
{
// Reads Lang/h2_spell_effects.json and hooks the battle animations of Ice Bolt (Cold Ray), Lightning Bolt and
// Death Ripple.
void Install(PatcherInstance *patcher);
} // namespace h2_spell_effects
