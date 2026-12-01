#pragma once
#include "framework.h"

namespace smooth_missiles
{
// Reads Lang/smooth_missiles.json and hooks the missile flight of ranged attacks.
void Install(PatcherInstance *patcher);
} // namespace smooth_missiles
