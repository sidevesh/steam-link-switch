// Presents the Switch's controllers to SDL (and so to Steam Link) as virtual gamepads that match
// what is really connected: Pro Controller, Joy-Con pair, single Joy-Con or handheld.
#pragma once
#include <stdbool.h>

void pads_pump(void);          // once per SDL event pump, from the lifecycle code
void pads_stop_rumble(void);   // the PC only sends changes, so a running motor must be stopped here
bool slink_pads_active(void);  // tells the patched SDL to keep its stock controller driver quiet
