#ifndef EG_TOOL_ENV_H
#define EG_TOOL_ENV_H

#include "eg_hw.h"

/* Environment for the CLI bring-up tools: prometheus.library, the GPU and
 * its parent bridge, EClock timing, printf logging. */

struct ToolEnv {
    struct EgHw Hw;
    ULONG EClockHz;
    ULONG GpuCpuBar[EG_MAX_BARS];
};

/* Opens libraries/timer, finds the Radeon and its bridge, reads BARs,
 * verifies the bus set-up (eg_pci_check) and maps. Does not touch VRAM. */
BOOL tool_open(struct ToolEnv *env);
void tool_close(struct ToolEnv *env);

ULONG tool_ticks(void);
ULONG tool_ticks_to_us(struct ToolEnv *env, ULONG ticks);
BOOL tool_arg(int argc, char **argv, const char *name);
/* NAME=value argument (case-insensitive name), or NULL */
const char *tool_opt(int argc, char **argv, const char *name);
/* read a whole file into a fresh buffer (free with free()) */
UBYTE *tool_load(const char *path, ULONG *size);
BOOL tool_save(const char *path, const UBYTE *data, ULONG size);

#endif
