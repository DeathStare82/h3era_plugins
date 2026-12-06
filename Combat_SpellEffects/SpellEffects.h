#pragma once
#include "framework.h"

namespace spell_effects
{
// Reads Lang/spell_effects.json and hooks the battle animations of Ice Bolt (Cold Ray), Lightning Bolt and
// Death Ripple.
void Install(PatcherInstance *patcher);
} // namespace spell_effects
