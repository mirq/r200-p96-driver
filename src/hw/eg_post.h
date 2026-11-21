#ifndef EG_POST_H
#define EG_POST_H

#include "eg_hw.h"

/* Linux radeon_card_posted(): a CRTC enabled or CONFIG_MEMSIZE set */
BOOL eg_posted(struct EgHw *hw);
/* ASIC_Init through the AtomBIOS (hw->Atom must be initialised), then the
 * Cedar golden registers. Fills hw->VramSize. */
BOOL eg_post(struct EgHw *hw);
/* Read VRAM size and channel set-up (after POST). */
BOOL eg_mc_info(struct EgHw *hw, ULONG *channels, ULONG *chansize);
/* Memory controller: VRAM at GPU address 0, HDP non-surface aperture over
 * all of it, VGA aperture and renderer off (Linux evergreen_mc_program,
 * without AGP/GART). */
BOOL eg_mc_program(struct EgHw *hw);
/* All interrupt sources off (nothing in this driver uses interrupts) */
void eg_irq_off(struct EgHw *hw);
/* Flush the host data path after CPU writes to VRAM */
void eg_hdp_flush(struct EgHw *hw);
/* GPU temperature in degrees C (CG_MULT_THERMAL_STATUS), -1 if unknown */
LONG eg_temperature(struct EgHw *hw);

#define EG_NUM_CRTC 4
extern const ULONG eg_crtc_offsets[6];

#endif
