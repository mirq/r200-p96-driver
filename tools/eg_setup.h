#ifndef EG_SETUP_H
#define EG_SETUP_H
#include "tool_env.h"
/* Common bring-up for tools: ROM, AtomBIOS, POST when cold, memory
 * controller, interrupts off. Returns FALSE (and prints why) on failure. */
BOOL tool_bringup(struct ToolEnv *env, BOOL forcePost);
void tool_bringdown(struct ToolEnv *env);
#endif
