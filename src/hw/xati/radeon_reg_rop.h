/* ROP3 codes and CP packet headers from xf86-video-ati radeon_reg.h (MIT) */
#ifndef RADEON_REG_ROP_H
#define RADEON_REG_ROP_H
#define RADEON_ROP3_ZERO             0x00000000
#define RADEON_ROP3_DSa              0x00880000
#define RADEON_ROP3_SDna             0x00440000
#define RADEON_ROP3_S                0x00cc0000
#define RADEON_ROP3_DSna             0x00220000
#define RADEON_ROP3_D                0x00aa0000
#define RADEON_ROP3_DSx              0x00660000
#define RADEON_ROP3_DSo              0x00ee0000
#define RADEON_ROP3_DSon             0x00110000
#define RADEON_ROP3_DSxn             0x00990000
#define RADEON_ROP3_Dn               0x00550000
#define RADEON_ROP3_SDno             0x00dd0000
#define RADEON_ROP3_Sn               0x00330000
#define RADEON_ROP3_DSno             0x00bb0000
#define RADEON_ROP3_DSan             0x00770000
#define RADEON_ROP3_ONE              0x00ff0000
#define RADEON_ROP3_DPa              0x00a00000
#define RADEON_ROP3_PDna             0x00500000
#define RADEON_ROP3_P                0x00f00000
#define RADEON_ROP3_DPna             0x000a0000
#define RADEON_ROP3_D                0x00aa0000
#define RADEON_ROP3_DPx              0x005a0000
#define RADEON_ROP3_DPo              0x00fa0000
#define RADEON_ROP3_DPon             0x00050000
#define RADEON_ROP3_PDxn             0x00a50000
#define RADEON_ROP3_PDno             0x00f50000
#define RADEON_ROP3_Pn               0x000f0000
#define RADEON_ROP3_DPno             0x00af0000
#define RADEON_ROP3_DPan             0x005f0000
#define RADEON_CP_PACKET0                           0x00000000
#define RADEON_CP_PACKET3                           0xC0000000
#define CP_PACKET0(reg, n) (RADEON_CP_PACKET0 | ((ULONG)(n) << 16) | ((reg) >> 2))
#endif
