#include "mikupan/mikupan_region.h"
#ifndef MIKUPAN_AUTOMATION_H
#define MIKUPAN_AUTOMATION_H

/// Scripted play for testing. Off unless the MIKUPAN_AUTOMATION environment
/// variable names a command file; tools/automation.md documents the commands.

MIKUPAN_NAMESPACE_BEGIN

/// Run the commands due this frame. Call once per frame, before the game reads
/// its input. Returns 0 once the script has asked the game to quit.
int MikuPan_AutomationStep(void);
void MikuPan_AutomationShutdown(void);

MIKUPAN_NAMESPACE_END
#endif //MIKUPAN_AUTOMATION_H
