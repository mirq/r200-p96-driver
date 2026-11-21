#ifndef EG_REGS_H
#define EG_REGS_H

/* Evergreen (Cedar) register offsets used by the driver. Values from the
 * Linux radeon headers (evergreend.h, evergreen_reg.h, r600_reg.h,
 * r500_reg.h; MIT). Byte offsets into the MMIO BAR. */

/* ---- bus / ROM -------------------------------------------------------- */
#define RADEON_VIPH_CONTROL        0x0c40
#define   RADEON_VIPH_EN           (1UL << 21)
#define R600_BUS_CNTL              0x5420
#define   R600_BIOS_ROM_DIS        (1UL << 1)
#define R600_ROM_CNTL              0x1600
#define   R600_SCK_OVERWRITE       (1UL << 1)
#define AVIVO_VGA_RENDER_CONTROL   0x0300
#define   AVIVO_VGA_VSTATUS_CNTL_MASK (3UL << 16)
#define AVIVO_D1VGA_CONTROL        0x0330
#define AVIVO_D2VGA_CONTROL        0x0338
#define   AVIVO_DVGA_CONTROL_MODE_ENABLE   (1UL << 0)
#define   AVIVO_DVGA_CONTROL_TIMING_SELECT (1UL << 8)
#define EVERGREEN_D3VGA_CONTROL    0x3e0
#define EVERGREEN_D4VGA_CONTROL    0x3e4
#define EVERGREEN_D5VGA_CONTROL    0x3e8
#define EVERGREEN_D6VGA_CONTROL    0x3ec
#define VGA_HDP_CONTROL            0x328
#define   VGA_MEMORY_DISABLE       (1UL << 4)
#define EVERGREEN_VGA_MEMORY_BASE_ADDRESS      0x310
#define EVERGREEN_VGA_MEMORY_BASE_ADDRESS_HIGH 0x324

/* ---- scratch / BIOS --------------------------------------------------- */
#define R600_BIOS_0_SCRATCH        0x1724
#define R600_BIOS_SCRATCH_COUNT    8
#define CONFIG_MEMSIZE             0x5428

/* ---- memory controller / HDP ----------------------------------------- */
#define MC_SHARED_CHMAP            0x2004
#define   NOOFCHAN_SHIFT           12
#define   NOOFCHAN_MASK            0x00003000UL
#define MC_SHARED_BLACKOUT_CNTL    0x20ac
#define   BLACKOUT_MODE_MASK       0x00000007UL
#define MC_ARB_RAMCFG_CHANSIZE_MASK     0x00000100UL
#define MC_ARB_RAMCFG_CHANSIZE_OVERRIDE (1UL << 11)
#define MC_ARB_RAMCFG              0x2760
#define MC_VM_AGP_TOP              0x2028
#define MC_VM_AGP_BOT              0x202C
#define MC_VM_AGP_BASE             0x2030
#define MC_VM_FB_LOCATION          0x2024
#define MC_VM_SYSTEM_APERTURE_LOW_ADDR     0x2034
#define MC_VM_SYSTEM_APERTURE_HIGH_ADDR    0x2038
#define MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR 0x203C
#define MC_VM_MD_L1_TLB0_CNTL      0x2654
#define MC_VM_MB_L1_TLB0_CNTL      0x2234
#define SRBM_STATUS                0x0E50
#define   SRBM_MC_BUSY_MASK        0x00001F00UL
#define HDP_HOST_PATH_CNTL         0x2C00
#define HDP_NONSURFACE_BASE        0x2C04
#define HDP_NONSURFACE_INFO        0x2C08
#define HDP_NONSURFACE_SIZE        0x2C0C
#define HDP_MEM_COHERENCY_FLUSH_CNTL 0x5480
#define HDP_REG_COHERENCY_FLUSH_CNTL 0x54A0
#define HDP_MISC_CNTL              0x2F4C
#define BIF_FB_EN                  0x5490
#define   FB_READ_EN               (1UL << 0)
#define   FB_WRITE_EN              (1UL << 1)

/* ---- thermal ------------------------------------------------------------ */
#define CG_MULT_THERMAL_STATUS     0x740
#define   ASIC_T_SHIFT             16
#define   ASIC_T_MASK              0x07FF0000UL

/* ---- display (DCE4); CRTC0 offsets, +EG_CRTC_OFFSET(n) ----------------- */
#define EG_CRTC0_OFFSET            0x0000
#define EG_CRTC1_OFFSET            (0x79f0 - 0x6df0)
#define EVERGREEN_GRPH_ENABLE      0x6800
#define EVERGREEN_GRPH_CONTROL     0x6804
#define   EG_GRPH_DEPTH(x)         (((x) & 0x3UL) << 0)
#define   EG_GRPH_FORMAT(x)        (((x) & 0x7UL) << 8)
#define   EG_GRPH_ARRAY_MODE(x)    (((x) & 0x7UL) << 20)
#define EVERGREEN_GRPH_LUT_10BIT_BYPASS_CONTROL 0x6808
#define EVERGREEN_GRPH_SWAP_CONTROL 0x680c
#define   EG_GRPH_ENDIAN_SWAP(x)   (((x) & 0x3UL) << 0)
#define   EG_GRPH_ENDIAN_NONE      0
#define   EG_GRPH_ENDIAN_8IN16     1
#define   EG_GRPH_ENDIAN_8IN32     2
#define   EG_GRPH_RED_CROSSBAR(x)  (((x) & 0x3UL) << 4)
#define   EG_GRPH_GREEN_CROSSBAR(x) (((x) & 0x3UL) << 6)
#define   EG_GRPH_BLUE_CROSSBAR(x) (((x) & 0x3UL) << 8)
#define   EG_GRPH_ALPHA_CROSSBAR(x) (((x) & 0x3UL) << 10)
#define EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS   0x6810
#define EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS 0x6814
#define EVERGREEN_GRPH_PITCH       0x6818
#define EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH   0x681c
#define EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH 0x6820
#define EVERGREEN_GRPH_SURFACE_OFFSET_X 0x6824
#define EVERGREEN_GRPH_SURFACE_OFFSET_Y 0x6828
#define EVERGREEN_GRPH_X_START     0x682c
#define EVERGREEN_GRPH_Y_START     0x6830
#define EVERGREEN_GRPH_X_END       0x6834
#define EVERGREEN_GRPH_Y_END       0x6838
#define EVERGREEN_GRPH_UPDATE      0x6844
#define   EG_GRPH_SURFACE_UPDATE_PENDING (1UL << 2)
#define   EG_GRPH_UPDATE_LOCK      (1UL << 16)
#define EVERGREEN_GRPH_FLIP_CONTROL 0x6848
#define EVERGREEN_CUR_CONTROL      0x6998
#define   EG_CURSOR_EN             (1UL << 0)
#define   EG_CURSOR_MODE(x)        (((x) & 0x3UL) << 8)
#define   EG_CURSOR_24_8_UNPRE_MULT 3
#define   EG_CURSOR_24_8_PRE_MULT  2
#define EVERGREEN_CUR_SURFACE_ADDRESS 0x699c
#define EVERGREEN_CUR_SIZE         0x69a0
#define EVERGREEN_CUR_SURFACE_ADDRESS_HIGH 0x69a4
#define EVERGREEN_CUR_POSITION     0x69a8
#define EVERGREEN_CUR_HOT_SPOT     0x69ac
#define EVERGREEN_CUR_UPDATE       0x69b8
#define   EG_CURSOR_UPDATE_LOCK    (1UL << 16)
#define EVERGREEN_DC_LUT_RW_MODE   0x69e0
#define EVERGREEN_DC_LUT_RW_INDEX  0x69e4
#define EVERGREEN_DC_LUT_SEQ_COLOR 0x69e8
#define EVERGREEN_DC_LUT_PWL_DATA  0x69ec
#define EVERGREEN_DC_LUT_30_COLOR  0x69f0
#define EVERGREEN_DC_LUT_VGA_ACCESS_ENABLE 0x69f4
#define EVERGREEN_DC_LUT_WRITE_EN_MASK 0x69f8
#define EVERGREEN_DC_LUT_AUTOFILL  0x69fc
#define EVERGREEN_DC_LUT_CONTROL   0x6a00
#define EVERGREEN_DC_LUT_BLACK_OFFSET_BLUE  0x6a04
#define EVERGREEN_DC_LUT_BLACK_OFFSET_GREEN 0x6a08
#define EVERGREEN_DC_LUT_BLACK_OFFSET_RED   0x6a0c
#define EVERGREEN_DC_LUT_WHITE_OFFSET_BLUE  0x6a10
#define EVERGREEN_DC_LUT_WHITE_OFFSET_GREEN 0x6a14
#define EVERGREEN_DC_LUT_WHITE_OFFSET_RED   0x6a18
#define EVERGREEN_DESKTOP_HEIGHT   0x6b04
#define EVERGREEN_VIEWPORT_START   0x6d70
#define EVERGREEN_VIEWPORT_SIZE    0x6d74
#define EVERGREEN_CRTC_V_BLANK_START_END 0x6e34
#define EVERGREEN_CRTC_CONTROL     0x6e70
#define   EG_CRTC_MASTER_EN        (1UL << 0)
#define   EG_CRTC_DISP_READ_REQUEST_DISABLE (1UL << 24)
#define EVERGREEN_CRTC_BLANK_CONTROL 0x6e74
#define   EG_CRTC_BLANK_DATA_EN    (1UL << 8)
#define EVERGREEN_CRTC_STATUS      0x6e8c
#define   EG_CRTC_V_BLANK          (1UL << 0)
#define EVERGREEN_CRTC_STATUS_POSITION 0x6e90
#define EVERGREEN_CRTC_STATUS_FRAME_COUNT 0x6e98 /* CRTC_STATUS_FRAME_COUNT */
#define EVERGREEN_MASTER_UPDATE_MODE 0x6ef8
#define EVERGREEN_CRTC_UPDATE_LOCK 0x6ed4
#define EVERGREEN_MASTER_UPDATE_LOCK 0x6ef4
#define EVERGREEN_DC_GPIO_HPD_MASK 0x64b0
#define EVERGREEN_DC_GPIO_HPD_A    0x64b4
#define EVERGREEN_DC_GPIO_HPD_EN   0x64b8
#define EVERGREEN_DC_GPIO_HPD_Y    0x64bc
#define DC_HPD1_INT_STATUS         0x601c
#define   DC_HPDx_SENSE            (1UL << 1)
#define DC_HPD1_CONTROL            0x6024
#define   DC_HPDx_EN               (1UL << 28)
#define EG_HPD_STRIDE              0xc   /* DC_HPD2_CONTROL - DC_HPD1_CONTROL */
#define DCCG_DISP_SLOW_SELECT_REG  0x4fc
#define D1VGA_CONTROL              AVIVO_D1VGA_CONTROL

/* ---- interrupts (kept off) -------------------------------------------- */
#define GRBM_INT_CNTL              0x8060
#define CP_INT_CNTL                0xc124
#define SRBM_INT_CNTL              0x0EA0
#define IH_RB_CNTL                 0x3e00
#define IH_CNTL                    0x3e18
#define INTERRUPT_CNTL             0x5468
#define DC_HPD1_INT_CONTROL        0x6020
#define INT_MASK                   0x6b40
#define GRPH_INT_CONTROL           0x685c

/* ---- graphics engine / CP --------------------------------------------- */
#define GRBM_CNTL                  0x8000
#define GRBM_STATUS                0x8010
#define   GRBM_GUI_ACTIVE          (1UL << 31)
#define GRBM_STATUS_SE0            0x8014
#define GRBM_SOFT_RESET            0x8020
#define   SOFT_RESET_CP            (1UL << 0)
#define   SOFT_RESET_CB            (1UL << 1)
#define   SOFT_RESET_DB            (1UL << 3)
#define   SOFT_RESET_PA            (1UL << 5)
#define   SOFT_RESET_SC            (1UL << 6)
#define   SOFT_RESET_SPI           (1UL << 8)
#define   SOFT_RESET_SH            (1UL << 9)
#define   SOFT_RESET_SX            (1UL << 10)
#define   SOFT_RESET_TC            (1UL << 11)
#define   SOFT_RESET_TA            (1UL << 12)
#define   SOFT_RESET_VC            (1UL << 13)
#define   SOFT_RESET_VGT           (1UL << 14)
#define SRBM_SOFT_RESET            0x0E60
#define CP_ME_CNTL                 0x86D8
#define   CP_ME_HALT               (1UL << 28)
#define   CP_PFP_HALT              (1UL << 26)
#define CP_ME_RAM_DATA             0xC160
#define CP_ME_RAM_RADDR            0xC158
#define CP_ME_RAM_WADDR            0xC15C
#define CP_PFP_UCODE_ADDR          0xC150
#define CP_PFP_UCODE_DATA          0xC154
#define CP_RB_BASE                 0xC100
#define CP_RB_CNTL                 0xC104
#define   RB_BUFSZ(x)              ((x) << 0)
#define   RB_BLKSZ(x)              ((x) << 8)
#define   RB_NO_UPDATE             (1UL << 27)
#define   RB_RPTR_WR_ENA           (1UL << 31)
#define   BUF_SWAP_32BIT           (2UL << 16)
#define CP_RB_RPTR_ADDR            0xC10C
#define CP_RB_RPTR_ADDR_HI         0xC110
#define CP_RB_WPTR                 0xC114
#define CP_RB_WPTR_ADDR            0xC118
#define CP_RB_WPTR_ADDR_HI         0xC11C
#define CP_RB_RPTR                 0x8700
#define CP_RB_RPTR_WR              0xC108
#define CP_RB_WPTR_DELAY           0x8704
#define CP_SEM_WAIT_TIMER          0x85BC
#define CP_SEM_INCOMPLETE_TIMER_CNTL 0x85C8
#define CP_DEBUG                   0xC1FC
#define CP_STAT                    0x8680
#define CP_COHER_CNTL2             0x85E8
#define CP_PERFMON_CNTL            0x87FC
#define CP_QUEUE_THRESHOLDS        0x8760
#define CP_MEQ_THRESHOLDS          0x8764
#define SCRATCH_REG0               0x8500
#define SCRATCH_UMSK               0x8540
#define SCRATCH_ADDR               0x8544
#define WAIT_UNTIL                 0x8040

#define GB_ADDR_CONFIG             0x98F8
#define HDP_ADDR_CONFIG            0x2F48
#define DMIF_ADDR_CONFIG           0xBD4
#define CEDAR_GB_ADDR_CONFIG_GOLDEN 0x02010001UL

/* ---- CP packets -------------------------------------------------------- */
#define PACKET0(reg, n)  ((0UL << 30) | (((reg) >> 2) & 0xFFFF) | (((n) & 0x3FFF) << 16))
#define PACKET2          (2UL << 30)
#define PACKET3(op, n)   ((3UL << 30) | (((op) & 0xFF) << 8) | (((n) & 0x3FFF) << 16))
#define PACKET3_NOP                     0x10
#define PACKET3_INDEX_TYPE              0x2A
#define PACKET3_DRAW_INDEX_AUTO         0x2D
#define PACKET3_NUM_INSTANCES           0x2F
#define PACKET3_INDIRECT_BUFFER         0x32
#define PACKET3_SURFACE_SYNC            0x43
#define   PACKET3_CB0_DEST_BASE_ENA     (1UL << 6)
#define   PACKET3_TC_ACTION_ENA         (1UL << 23)
#define   PACKET3_VC_ACTION_ENA         (1UL << 24)
#define   PACKET3_CB_ACTION_ENA         (1UL << 25)
#define   PACKET3_DB_ACTION_ENA         (1UL << 26)
#define   PACKET3_SH_ACTION_ENA         (1UL << 27)
#define   PACKET3_SX_ACTION_ENA         (1UL << 28)
#define PACKET3_ME_INITIALIZE           0x44
#define PACKET3_EVENT_WRITE             0x46
#define PACKET3_EVENT_WRITE_EOP         0x47
#define PACKET3_MEM_WRITE               0x3D
#define PACKET3_PREAMBLE_CNTL           0x4A
#define   PACKET3_PREAMBLE_BEGIN_CLEAR_STATE (2UL << 28)
#define   PACKET3_PREAMBLE_END_CLEAR_STATE   (3UL << 28)
#define PACKET3_CLEAR_STATE             0x12
#define PACKET3_CONTEXT_CONTROL         0x28
#define PACKET3_MODE_CONTROL            0x18
#define PACKET3_SET_CONFIG_REG          0x68
#define   PACKET3_SET_CONFIG_REG_START  0x00008000UL
#define PACKET3_SET_CONTEXT_REG         0x69
#define   PACKET3_SET_CONTEXT_REG_START 0x00028000UL
#define PACKET3_SET_RESOURCE            0x6D
#define   PACKET3_SET_RESOURCE_START    0x00030000UL
#define PACKET3_SET_SAMPLER             0x6E
#define   PACKET3_SET_SAMPLER_START     0x0003C000UL
#define PACKET3_SET_CTL_CONST           0x6F
#define   PACKET3_SET_CTL_CONST_START   0x0003cff0UL
#define PACKET3_SET_ALU_CONST           0x6A
#define   PACKET3_SET_ALU_CONST_START   0x00030000UL
#define PACKET3_WAIT_REG_MEM            0x3C
#define PACKET3_CP_DMA                  0x41
#define PACKET3_ME_INITIALIZE_DEVICE_ID(x) ((x) << 16)

#endif
