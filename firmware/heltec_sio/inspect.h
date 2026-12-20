#pragma once

#include "pad.h"

namespace sio {

using Line = char[176];
using Screen = uint8_t[8][128];

void describe(const Report &report, Line &line);
void render(const Report &report, Screen &screen, bool heartbeat);

} // namespace sio
