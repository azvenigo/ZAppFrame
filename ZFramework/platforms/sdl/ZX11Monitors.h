#pragma once

#include "ZTypes.h"
#include <vector>

// The monitors X has switched on, given its Display*; empty when that can't be told.
std::vector<ZRect> X11Monitors(void* pDisplay);
