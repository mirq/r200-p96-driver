#ifndef EG_ATOM_H
#define EG_ATOM_H

#include "eg_hw.h"

/* AtomBIOS interpreter on top of struct EgHw (hw->Bios must hold the
 * image). Indices are the Linux GetIndexIntoMasterTable() values. */
BOOL eg_atom_init(struct EgHw *hw);
void eg_atom_fini(struct EgHw *hw);
int eg_atom_exec(struct EgHw *hw, int index, void *params);
BOOL eg_atom_has_cmd(struct EgHw *hw, int index, UBYTE *frev, UBYTE *crev);
BOOL eg_atom_data(struct EgHw *hw, int index, UWORD *size, UBYTE *frev,
                  UBYTE *crev, UWORD *offset);
int eg_atom_asic_init(struct EgHw *hw);

/* environment services (tool_env.c / chip / host mock) */
void *eg_atom_alloc(unsigned long size);
void eg_atom_free(void *p);
void eg_atom_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
