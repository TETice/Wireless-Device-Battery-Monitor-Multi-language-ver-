#pragma once
#include "drivers.h"

namespace dji {
bool NeedsBinding();
DWORD BindReceiver();
void Poll(PollContext& ctx);
}
