/*
 * Display for Cedar (DCE4): connectors from the AtomBIOS object table, the
 * pixel PLL, CRTC timing and encoders through AtomBIOS command tables, the
 * scanout surface, palette and arbitration through registers.
 *
 * Ported from Linux radeon (MIT): atombios_crtc.c (lock/enable/blank/
 * memreq, DTD timing, AdjustDisplayPll v3, SetPixelClock v5, DCPLL,
 * dce4_crtc_do_set_base, overscan/scaler), atombios_encoders.c (DAC
 * encoder/output control, SelectCRTC_Source v2, DIGxEncoderControl v3,
 * UNIPHYTransmitterControl v3), radeon_atombios.c (clock info, object
 * table, GPIO I2C and HPD lookup), radeon_display.c
 * (radeon_compute_pll_avivo), radeon_display.c dce4_crtc_load_lut and
 * evergreen.c (line buffer split, HPD).
 *
 * Big-endian scanout: pixels in VRAM are 68k-native; GRPH_SWAP_CONTROL
 * swaps 8-in-16 (16-bit formats) or 8-in-32 (32-bit) while fetching.
 */
#include "eg_hw.h"
#include "eg_regs.h"
#include "eg_mode.h"
#include "eg_post.h"
#include "eg_atom.h"
#include "atom/atom.h"

#define DC_LB_MEMORY_SPLIT          0x6b0c
#define PRIORITY_A_CNT              0x6b18
#define PRIORITY_B_CNT              0x6b1c
#define   PRIORITY_ALWAYS_ON        (1UL << 20)
#define PIPE0_ARBITRATION_CONTROL3  0x0bf0
#define PIPE0_LATENCY_CONTROL       0x0bf4
#define FMT_BIT_DEPTH_CONTROL       0x6fc8
#define DC_HPDx_TIMERS              (0x9c4UL | (0xfaUL << 16))
#define R600_BIOS_2_SCRATCH         0x172c
#define R600_BIOS_6_SCRATCH         0x173c

static const ULONG VgaControl[4] = {
    AVIVO_D1VGA_CONTROL, AVIVO_D2VGA_CONTROL,
    EVERGREEN_D3VGA_CONTROL, EVERGREEN_D4VGA_CONTROL
};

ULONG eg_fmt_bpp(ULONG fmt)
{
    switch (fmt) {
    case EG_FMT_CLUT8:
        return 1;
    case EG_FMT_ARGB8888_BE:
    case EG_FMT_BGRA8888_LE:
        return 4;
    default:
        return 2;
    }
}

const char *eg_conn_name(UBYTE type)
{
    static const char *const names[] = {
        "none", "VGA", "DVI-I", "DVI-D", "HDMI", "DP", "other"
    };
    return type <= EG_CONN_OTHER ? names[type] : "?";
}

int eg_conn_find(struct EgDisplay *d, UBYTE type)
{
    int i;
    for (i = 0; i < d->NumConn; ++i)
        if (d->Conn[i].Type == type)
            return i;
    return -1;
}

static BOOL IsDac(UWORD enc)
{
    UBYTE id = enc & OBJECT_ID_MASK;
    return id == ENCODER_OBJECT_ID_INTERNAL_KLDSCP_DAC1 ||
           id == ENCODER_OBJECT_ID_INTERNAL_KLDSCP_DAC2 ||
           id == ENCODER_OBJECT_ID_INTERNAL_DAC1 ||
           id == ENCODER_OBJECT_ID_INTERNAL_DAC2;
}

static BOOL IsDig(UWORD enc)
{
    UBYTE id = enc & OBJECT_ID_MASK;
    return id == ENCODER_OBJECT_ID_INTERNAL_UNIPHY ||
           id == ENCODER_OBJECT_ID_INTERNAL_UNIPHY1 ||
           id == ENCODER_OBJECT_ID_INTERNAL_UNIPHY2;
}

/* ---- FirmwareInfo -------------------------------------------------------- */

union firmware_info {
    ATOM_FIRMWARE_INFO info;
    ATOM_FIRMWARE_INFO_V1_2 info_12;
    ATOM_FIRMWARE_INFO_V1_3 info_13;
    ATOM_FIRMWARE_INFO_V1_4 info_14;
    ATOM_FIRMWARE_INFO_V2_1 info_21;
};

static BOOL ClockInfo(struct EgHw *hw, struct EgDisplay *d)
{
    UWORD off;
    UBYTE frev, crev;
    union firmware_info *fi;

    if (!eg_atom_data(hw, GetIndexIntoMasterTable(DATA, FirmwareInfo), NULL,
                      &frev, &crev, &off))
        return FALSE;
    fi = (union firmware_info *)(hw->Bios + off);
    d->RefFreq = le16_to_cpu(fi->info.usReferenceClock);
    if (frev < 2 && crev < 2)
        d->PllOutMin = le16_to_cpu(fi->info.usMinPixelClockPLL_Output);
    else
        d->PllOutMin = le32_to_cpu(fi->info_12.ulMinPixelClockPLL_Output);
    d->PllOutMax = le32_to_cpu(fi->info.ulMaxPixelClockPLL_Output);
    if (!d->PllOutMin)
        d->PllOutMin = 64800;
    d->PllInMin = le16_to_cpu(fi->info.usMinPixelClockPLL_Input);
    d->PllInMax = le16_to_cpu(fi->info.usMaxPixelClockPLL_Input);
    d->DispClk = (frev >= 2) ? le32_to_cpu(fi->info_21.ulDefaultDispEngineClkFreq) : 0;
    if (!d->DispClk)
        d->DispClk = 60000;
    d->MaxPixelClock = le16_to_cpu(fi->info.usMaxPixelClock);
    if (!d->MaxPixelClock)
        d->MaxPixelClock = 40000;
    eg_log(hw, "disp: FirmwareInfo %u.%u ref %lu.%02lu MHz, PLL out %lu-%lu, "
           "dispclk %lu, max pixel clock %lu (10 kHz)\n", frev, crev,
           (unsigned long)(d->RefFreq / 100), (unsigned long)(d->RefFreq % 100),
           (unsigned long)d->PllOutMin, (unsigned long)d->PllOutMax,
           (unsigned long)d->DispClk, (unsigned long)d->MaxPixelClock);
    return d->RefFreq != 0;
}

/* ---- GPIO I2C / HPD lookups ------------------------------------------- */

#define I2C_ASSIGN_SIZE 27   /* sizeof(ATOM_GPIO_I2C_ASSIGMENT), packed */

static BOOL LookupI2c(struct EgHw *hw, UBYTE id, struct EgI2cBus *bus)
{
    UWORD off, size;
    UBYTE frev, crev;
    int i, n;

    bus->Valid = 0;
    if (!eg_atom_data(hw, GetIndexIntoMasterTable(DATA, GPIO_I2C_Info), &size,
                      &frev, &crev, &off))
        return FALSE;
    n = (size - 4) / I2C_ASSIGN_SIZE;
    for (i = 0; i < n; ++i) {
        UBYTE g[I2C_ASSIGN_SIZE];
        int k;
        for (k = 0; k < I2C_ASSIGN_SIZE; ++k)
            g[k] = hw->Bios[off + 4 + i * I2C_ASSIGN_SIZE + k];
        /* board quirks from Linux radeon_lookup_i2c_gpio (DCE3/DCE4) */
        if (i == 4 && eg_bios16(g, 0) == 0x1fda && g[16] == 0x94)
            g[16] = 0x14;
        if (i == 7 && eg_bios16(g, 0) == 0x1936 && g[16] == 0) {
            g[16] = 0x97;
            g[21] = g[22] = g[23] = g[24] = 8;
        }
        if (g[16] != id)
            continue;
        bus->MaskClkReg = eg_bios16(g, 0) * 4UL;
        bus->EnClkReg = eg_bios16(g, 2) * 4UL;
        bus->YClkReg = eg_bios16(g, 4) * 4UL;
        bus->AClkReg = eg_bios16(g, 6) * 4UL;
        bus->MaskDataReg = eg_bios16(g, 8) * 4UL;
        bus->EnDataReg = eg_bios16(g, 10) * 4UL;
        bus->YDataReg = eg_bios16(g, 12) * 4UL;
        bus->ADataReg = eg_bios16(g, 14) * 4UL;
        bus->Id = g[16];
        bus->HwCapable = (g[16] & 0x80) ? 1 : 0;
        bus->MaskClk = 1UL << g[17];
        bus->EnClk = 1UL << g[18];
        bus->YClk = 1UL << g[19];
        bus->AClk = 1UL << g[20];
        bus->MaskData = 1UL << g[21];
        bus->EnData = 1UL << g[22];
        bus->YData = 1UL << g[23];
        bus->AData = 1UL << g[24];
        bus->Valid = bus->MaskClkReg != 0;
        return bus->Valid;
    }
    return FALSE;
}

static UBYTE LookupHpd(struct EgHw *hw, UBYTE gpio_id)
{
    UWORD off, size;
    UBYTE frev, crev;
    int i, n;

    if (!eg_atom_data(hw, GetIndexIntoMasterTable(DATA, GPIO_Pin_LUT), &size,
                      &frev, &crev, &off))
        return 0;
    n = (size - 4) / 4;
    for (i = 0; i < n; ++i) {
        const UBYTE *p = hw->Bios + off + 4 + i * 4;
        ULONG reg, mask;
        if (p[3] != gpio_id)
            continue;
        reg = eg_bios16(p, 0) * 4UL;
        mask = 1UL << p[2];
        if (reg != EVERGREEN_DC_GPIO_HPD_A)
            return 0;
        switch (mask) {
        case 1UL << 0: return 1;
        case 1UL << 8: return 2;
        case 1UL << 16: return 3;
        case 1UL << 24: return 4;
        case 1UL << 26: return 5;
        case 1UL << 28: return 6;
        default: return 0;
        }
    }
    return 0;
}

/* ---- object table -------------------------------------------------------- */

static UBYTE ConnType(UWORD obj)
{
    switch (obj & OBJECT_ID_MASK) {
    case CONNECTOR_OBJECT_ID_VGA:
        return EG_CONN_VGA;
    case CONNECTOR_OBJECT_ID_SINGLE_LINK_DVI_I:
    case CONNECTOR_OBJECT_ID_DUAL_LINK_DVI_I:
        return EG_CONN_DVI_I;
    case CONNECTOR_OBJECT_ID_SINGLE_LINK_DVI_D:
    case CONNECTOR_OBJECT_ID_DUAL_LINK_DVI_D:
        return EG_CONN_DVI_D;
    case CONNECTOR_OBJECT_ID_HDMI_TYPE_A:
    case CONNECTOR_OBJECT_ID_HDMI_TYPE_B:
        return EG_CONN_HDMI;
    case CONNECTOR_OBJECT_ID_DISPLAYPORT:
        return EG_CONN_DP;
    default:
        return EG_CONN_OTHER;
    }
}

static void ConnRecords(struct EgHw *hw, UWORD hdr, UWORD connObj,
                        struct EgConn *c)
{
    const UBYTE *b = hw->Bios;
    UWORD table = hdr + eg_bios16(b, hdr + 6);   /* usConnectorObjectTableOffset */
    UBYTE n = b[table], i;

    for (i = 0; i < n; ++i) {
        ULONG obj = table + 4 + i * 8;
        ULONG rec;
        int guard = 0;
        if (eg_bios16(b, obj) != connObj)
            continue;
        rec = hdr + eg_bios16(b, obj + 4);
        while (rec + 2 < hw->BiosSize && b[rec] != ATOM_RECORD_END_TYPE &&
               b[rec + 1] && ++guard < 32) {
            if (b[rec] == ATOM_I2C_RECORD_TYPE && !c->Ddc.Valid)
                LookupI2c(hw, b[rec + 2], &c->Ddc);
            else if (b[rec] == ATOM_HPD_INT_RECORD_TYPE)
                c->Hpd = LookupHpd(hw, b[rec + 2]);
            rec += b[rec + 1];
        }
        return;
    }
}

static BOOL ObjectTable(struct EgHw *hw, struct EgDisplay *d)
{
    UWORD hdr, path;
    UBYTE frev, crev, n, i;
    const UBYTE *b = hw->Bios;

    if (!eg_atom_data(hw, GetIndexIntoMasterTable(DATA, Object_Header), NULL,
                      &frev, &crev, &hdr))
        return FALSE;
    path = hdr + eg_bios16(b, hdr + 14);         /* usDisplayPathTableOffset */
    n = b[path];
    path += 4;
    d->NumConn = 0;
    for (i = 0; i < n && d->NumConn < EG_MAX_CONN; ++i) {
        UWORD tag = eg_bios16(b, path);
        UWORD size = eg_bios16(b, path + 2);
        UWORD conn = eg_bios16(b, path + 4);
        UWORD k, objs = (size - 8) / 2;
        struct EgConn *c = &d->Conn[d->NumConn];

        if (size < 8)
            break;
        memset(c, 0, sizeof(*c));
        c->ConnObj = conn;
        c->Devices = tag;
        c->Type = ConnType(conn);
        for (k = 0; k < objs; ++k) {
            UWORD o = eg_bios16(b, path + 8 + 2 * k);
            if (((o & OBJECT_TYPE_MASK) >> OBJECT_TYPE_SHIFT) ==
                GRAPH_OBJECT_TYPE_ENCODER && !c->EncObj)
                c->EncObj = o;
        }
        if (c->EncObj && (tag & (ATOM_DEVICE_CRT_SUPPORT | ATOM_DEVICE_DFP_SUPPORT))) {
            c->Analog = IsDac(c->EncObj);
            c->LinkB = ((c->EncObj & ENUM_ID_MASK) >> ENUM_ID_SHIFT) ==
                       GRAPH_OBJECT_ENUM_ID2;
            ConnRecords(hw, hdr, conn, c);
            eg_log(hw, "disp: path %u: %s connector %04x, encoder %04x%s, "
                   "devices %04x, HPD %u, DDC %s (id %02x)\n", d->NumConn,
                   eg_conn_name(c->Type), conn, c->EncObj,
                   c->LinkB ? " link B" : "", tag, c->Hpd,
                   c->Ddc.Valid ? "yes" : "no", c->Ddc.Id);
            d->NumConn++;
        }
        path += size;
    }
    return d->NumConn != 0;
}

/* ---- AtomBIOS command wrappers --------------------------------------------- */

static void CrtcCmd(struct EgHw *hw, int index, int crtc, UBYTE state)
{
    ENABLE_CRTC_PS_ALLOCATION args;
    memset(&args, 0, sizeof(args));
    args.ucCRTC = (UCHAR)crtc;
    args.ucEnable = state;
    eg_atom_exec(hw, index, &args);
}

static void LockCrtc(struct EgHw *hw, int crtc, UBYTE lock)
{
    CrtcCmd(hw, GetIndexIntoMasterTable(COMMAND, UpdateCRTC_DoubleBufferRegisters),
            crtc, lock);
}

static void BlankCrtc(struct EgHw *hw, int crtc, UBYTE state)
{
    BLANK_CRTC_PS_ALLOCATION args;
    memset(&args, 0, sizeof(args));
    args.ucCRTC = (UCHAR)crtc;
    args.ucBlanking = state;
    eg_atom_exec(hw, GetIndexIntoMasterTable(COMMAND, BlankCRTC), &args);
}

static void CrtcPower(struct EgHw *hw, int crtc, BOOL on)
{
    if (on) {
        CrtcCmd(hw, GetIndexIntoMasterTable(COMMAND, EnableCRTC), crtc, ATOM_ENABLE);
        CrtcCmd(hw, GetIndexIntoMasterTable(COMMAND, EnableCRTCMemReq), crtc,
                ATOM_ENABLE);
        BlankCrtc(hw, crtc, ATOM_DISABLE);
    } else {
        BlankCrtc(hw, crtc, ATOM_ENABLE);
        CrtcCmd(hw, GetIndexIntoMasterTable(COMMAND, EnableCRTCMemReq), crtc,
                ATOM_DISABLE);
        CrtcCmd(hw, GetIndexIntoMasterTable(COMMAND, EnableCRTC), crtc, ATOM_DISABLE);
    }
}

static void DispEngPll(struct EgHw *hw, ULONG dispclk)
{
    union {
        SET_PIXEL_CLOCK_PS_ALLOCATION base;
        PIXEL_CLOCK_PARAMETERS_V5 v5;
        PIXEL_CLOCK_PARAMETERS_V6 v6;
    } args;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, SetPixelClock);

    if (!eg_atom_has_cmd(hw, index, &frev, &crev))
        return;
    memset(&args, 0, sizeof(args));
    if (frev == 1 && crev == 5) {
        args.v5.ucCRTC = ATOM_CRTC_INVALID;
        args.v5.usPixelClock = cpu_to_le16(dispclk);
        args.v5.ucPpll = ATOM_DCPLL;
    } else if (frev == 1 && crev == 6) {
        args.v6.ulDispEngClkFreq = cpu_to_le32(dispclk);
        args.v6.ucPpll = ATOM_DCPLL;
    } else {
        eg_log(hw, "disp: SetPixelClock %u.%u not supported\n", frev, crev);
        return;
    }
    eg_atom_exec(hw, index, &args);
}

static UBYTE EncoderMode(const struct EgConn *c)
{
    return c->Analog ? ATOM_ENCODER_MODE_CRT : ATOM_ENCODER_MODE_DVI;
}

static int DigEncoder(const struct EgConn *c)
{
    switch (c->EncObj & OBJECT_ID_MASK) {
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY:
        return c->LinkB ? 1 : 0;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY1:
        return c->LinkB ? 3 : 2;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY2:
        return c->LinkB ? 5 : 4;
    }
    return -1;
}

static void Transmitter(struct EgHw *hw, const struct EgConn *c, UBYTE action,
                        ULONG clockKHz, int pll)
{
    union {
        DIG_TRANSMITTER_CONTROL_PARAMETERS_V3 v3;
        UBYTE pad[32];
    } args;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, UNIPHYTransmitterControl);
    int dig = DigEncoder(c);

    if (!eg_atom_has_cmd(hw, index, &frev, &crev) || dig < 0)
        return;
    if (frev != 1 || crev != 3) {
        eg_log(hw, "disp: transmitter control %u.%u not supported\n", frev, crev);
        return;
    }
    memset(&args, 0, sizeof(args));
    args.v3.ucAction = action;
    if (action == ATOM_TRANSMITTER_ACTION_INIT)
        args.v3.usInitInfo = cpu_to_le16(c->ConnObj & OBJECT_ID_MASK);
    else
        args.v3.usPixelClock = cpu_to_le16(clockKHz / 10);
    args.v3.ucLaneNum = 4;  /* single link */
    if (c->LinkB)
        args.v3.acConfig.ucLinkSel = 1;
    if (dig & 1)
        args.v3.acConfig.ucEncoderSel = 1;
    args.v3.acConfig.ucRefClkSource = (UCHAR)pll;
    switch (c->EncObj & OBJECT_ID_MASK) {
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY1:
        args.v3.acConfig.ucTransmitterSel = 1;
        break;
    case ENCODER_OBJECT_ID_INTERNAL_UNIPHY2:
        args.v3.acConfig.ucTransmitterSel = 2;
        break;
    default:
        args.v3.acConfig.ucTransmitterSel = 0;
        break;
    }
    /* Linux: DFP coherent mode is the default (radeon_atombios dig->coherent_mode) */
    args.v3.acConfig.fCoherentMode = 1;
    eg_atom_exec(hw, index, &args);
}

static void DigEncoderSetup(struct EgHw *hw, const struct EgConn *c,
                            UBYTE action, ULONG clockKHz)
{
    union {
        DIG_ENCODER_CONTROL_PARAMETERS_V3 v3;
        UBYTE pad[32];
    } args;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, DIGxEncoderControl);
    int dig = DigEncoder(c);

    if (!eg_atom_has_cmd(hw, index, &frev, &crev) || dig < 0)
        return;
    if (frev != 1 || (crev != 2 && crev != 3)) {
        eg_log(hw, "disp: DIG encoder control %u.%u not supported\n", frev, crev);
        return;
    }
    memset(&args, 0, sizeof(args));
    args.v3.ucAction = action;
    args.v3.usPixelClock = cpu_to_le16(clockKHz / 10);
    args.v3.ucEncoderMode = EncoderMode(c);
    args.v3.ucLaneNum = 4;
    args.v3.acConfig.ucDigSel = (UCHAR)dig;
    args.v3.ucBitPerColor = PANEL_8BIT_PER_COLOR;
    eg_atom_exec(hw, index, &args);
}

static void DacSetup(struct EgHw *hw, const struct EgConn *c, UBYTE action,
                     ULONG clockKHz)
{
    DAC_ENCODER_CONTROL_PS_ALLOCATION args;
    int index = (c->EncObj & OBJECT_ID_MASK) == ENCODER_OBJECT_ID_INTERNAL_KLDSCP_DAC2 ?
        GetIndexIntoMasterTable(COMMAND, DAC2EncoderControl) :
        GetIndexIntoMasterTable(COMMAND, DAC1EncoderControl);

    memset(&args, 0, sizeof(args));
    args.ucAction = action;
    args.ucDacStandard = ATOM_DAC1_PS2;
    args.usPixelClock = cpu_to_le16(clockKHz / 10);
    eg_atom_exec(hw, index, &args);
}

static void DacOutput(struct EgHw *hw, const struct EgConn *c, UBYTE action)
{
    DISPLAY_DEVICE_OUTPUT_CONTROL_PS_ALLOCATION args;
    int index = (c->EncObj & OBJECT_ID_MASK) == ENCODER_OBJECT_ID_INTERNAL_KLDSCP_DAC2 ?
        GetIndexIntoMasterTable(COMMAND, DAC2OutputControl) :
        GetIndexIntoMasterTable(COMMAND, DAC1OutputControl);

    memset(&args, 0, sizeof(args));
    args.ucAction = action;
    eg_atom_exec(hw, index, &args);
}

static void EncoderDpms(struct EgHw *hw, const struct EgConn *c, BOOL on,
                        ULONG clockKHz, int pll)
{
    if (c->Analog) {
        DacOutput(hw, c, on ? ATOM_ENABLE : ATOM_DISABLE);
    } else if (on) {
        DigEncoderSetup(hw, c, ATOM_ENCODER_CMD_SETUP, clockKHz);
        Transmitter(hw, c, ATOM_TRANSMITTER_ACTION_ENABLE, clockKHz, pll);
    } else {
        Transmitter(hw, c, ATOM_TRANSMITTER_ACTION_DISABLE, clockKHz, pll);
    }
}

static void CrtcSource(struct EgHw *hw, const struct EgConn *c, int crtc)
{
    union {
        SELECT_CRTC_SOURCE_PS_ALLOCATION v1;
        SELECT_CRTC_SOURCE_PARAMETERS_V2 v2;
    } args;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, SelectCRTC_Source);

    if (!eg_atom_has_cmd(hw, index, &frev, &crev))
        return;
    memset(&args, 0, sizeof(args));
    if (frev == 1 && crev == 2) {
        static const UBYTE digIds[6] = {
            ASIC_INT_DIG1_ENCODER_ID, ASIC_INT_DIG2_ENCODER_ID,
            ASIC_INT_DIG3_ENCODER_ID, ASIC_INT_DIG4_ENCODER_ID,
            ASIC_INT_DIG5_ENCODER_ID, ASIC_INT_DIG6_ENCODER_ID
        };
        args.v2.ucCRTC = (UCHAR)crtc;
        args.v2.ucEncodeMode = EncoderMode(c);
        if (c->Analog)
            args.v2.ucEncoderID =
                (c->EncObj & OBJECT_ID_MASK) == ENCODER_OBJECT_ID_INTERNAL_KLDSCP_DAC2 ?
                ASIC_INT_DAC2_ENCODER_ID : ASIC_INT_DAC1_ENCODER_ID;
        else
            args.v2.ucEncoderID = digIds[DigEncoder(c) >= 0 ? DigEncoder(c) % 6 : 0];
    } else {
        args.v1.ucCRTC = (UCHAR)crtc;
        args.v1.ucDevice = c->Analog ? ATOM_DEVICE_CRT1_INDEX : ATOM_DEVICE_DFP1_INDEX;
    }
    eg_atom_exec(hw, index, &args);
}

/* ---- PLL ------------------------------------------------------------------ */

static ULONG Gcd(ULONG a, ULONG b)
{
    while (b) {
        ULONG t = a % b;
        a = b;
        b = t;
    }
    return a;
}

#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define DIV_ROUND_CLOSEST(n, d) (((n) + (d) / 2) / (d))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static void ReduceRatio(ULONG *nom, ULONG *den, ULONG nom_min, ULONG den_min)
{
    ULONG tmp = Gcd(*nom, *den);
    *nom /= tmp;
    *den /= tmp;
    if (*nom < nom_min) {
        tmp = DIV_ROUND_UP(nom_min, *nom);
        *nom *= tmp;
        *den *= tmp;
    }
    if (*den < den_min) {
        tmp = DIV_ROUND_UP(den_min, *den);
        *nom *= tmp;
        *den *= tmp;
    }
}

static void FbRefDiv(ULONG nom, ULONG den, ULONG post_div, ULONG fb_div_max,
                     ULONG ref_div_max, ULONG *fb_div, ULONG *ref_div)
{
    ref_div_max = MAX(MIN(100 / post_div, ref_div_max), 1UL);
    *ref_div = MIN(MAX(den / post_div, 1UL), ref_div_max);
    *fb_div = DIV_ROUND_CLOSEST(nom * *ref_div * post_div, den);
    if (*fb_div > fb_div_max) {
        *ref_div = (*ref_div * fb_div_max) / (*fb_div);
        *fb_div = fb_div_max;
    }
}

void eg_pll_compute(const struct EgPll *pll, ULONG freq, ULONG *dot_clock_p,
                    ULONG *fb_div_p, ULONG *frac_fb_div_p, ULONG *ref_div_p,
                    ULONG *post_div_p)
{
    /* freq in kHz (Linux: adjusted_clock) */
    ULONG target_clock = (pll->Flags & EG_PLL_USE_FRAC_FB_DIV) ? freq : freq / 10;
    ULONG fb_div_min = pll->MinFbDiv, fb_div_max = pll->MaxFbDiv, fb_div;
    ULONG post_div_min, post_div_max, post_div;
    ULONG ref_div_min, ref_div_max, ref_div;
    ULONG post_div_best, diff_best;
    ULONG nom, den;

    if (pll->Flags & EG_PLL_USE_FRAC_FB_DIV) {
        fb_div_min *= 10;
        fb_div_max *= 10;
    }
    ref_div_min = (pll->Flags & EG_PLL_USE_REF_DIV) ? pll->RefDiv : pll->MinRefDiv;
    if ((pll->Flags & EG_PLL_USE_FRAC_FB_DIV) && (pll->Flags & EG_PLL_USE_REF_DIV))
        ref_div_max = pll->RefDiv;
    else
        ref_div_max = pll->MaxRefDiv;

    if (pll->Flags & EG_PLL_USE_POST_DIV) {
        post_div_min = post_div_max = pll->PostDiv;
    } else {
        ULONG vco_min = pll->PllOutMin, vco_max = pll->PllOutMax;
        if (pll->Flags & EG_PLL_USE_FRAC_FB_DIV) {
            vco_min *= 10;
            vco_max *= 10;
        }
        post_div_min = vco_min / target_clock;
        if (target_clock * post_div_min < vco_min)
            ++post_div_min;
        if (post_div_min < pll->MinPostDiv)
            post_div_min = pll->MinPostDiv;
        post_div_max = vco_max / target_clock;
        if (target_clock * post_div_max > vco_max)
            --post_div_max;
        if (post_div_max > pll->MaxPostDiv)
            post_div_max = pll->MaxPostDiv;
    }

    nom = target_clock;
    den = pll->RefFreq;
    ReduceRatio(&nom, &den, fb_div_min, post_div_min);

    post_div_best = post_div_max;
    diff_best = 0xffffffffUL;
    for (post_div = post_div_min; post_div <= post_div_max; ++post_div) {
        ULONG diff, got;
        FbRefDiv(nom, den, post_div, fb_div_max, ref_div_max, &fb_div, &ref_div);
        got = (pll->RefFreq * fb_div) / (ref_div * post_div);
        diff = got > target_clock ? got - target_clock : target_clock - got;
        if (diff <= diff_best) {
            post_div_best = post_div;
            diff_best = diff;
        }
    }
    post_div = post_div_best;
    FbRefDiv(nom, den, post_div, fb_div_max, ref_div_max, &fb_div, &ref_div);
    ReduceRatio(&fb_div, &ref_div, fb_div_min, ref_div_min);

    if ((pll->Flags & EG_PLL_USE_FRAC_FB_DIV) && (fb_div % 10)) {
        fb_div_min = MAX(fb_div_min, (9 - (fb_div % 10)) * 20 + 50);
        if (fb_div < fb_div_min) {
            ULONG tmp = DIV_ROUND_UP(fb_div_min, fb_div);
            fb_div *= tmp;
            ref_div *= tmp;
        }
    }
    if (pll->Flags & EG_PLL_USE_FRAC_FB_DIV) {
        *fb_div_p = fb_div / 10;
        *frac_fb_div_p = fb_div % 10;
    } else {
        *fb_div_p = fb_div;
        *frac_fb_div_p = 0;
    }
    *dot_clock_p = ((pll->RefFreq * *fb_div_p * 10) +
                    (pll->RefFreq * *frac_fb_div_p)) / (ref_div * post_div * 10);
    *ref_div_p = ref_div;
    *post_div_p = post_div;
}

/* AdjustDisplayPll v3: the clock the encoder wants, plus fixed dividers */
static ULONG AdjustPll(struct EgHw *hw, const struct EgConn *c, ULONG clockKHz,
                       struct EgPll *pll)
{
    union {
        ADJUST_DISPLAY_PLL_PS_ALLOCATION v1;
        ADJUST_DISPLAY_PLL_PS_ALLOCATION_V3 v3;
    } args;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, AdjustDisplayPll);
    ULONG adjusted = clockKHz;

    if (!eg_atom_has_cmd(hw, index, &frev, &crev))
        return adjusted;
    memset(&args, 0, sizeof(args));
    if (frev == 1 && (crev == 1 || crev == 2)) {
        args.v1.usPixelClock = cpu_to_le16(clockKHz / 10);
        args.v1.ucTransmitterID = c->EncObj & OBJECT_ID_MASK;
        args.v1.ucEncodeMode = EncoderMode(c);
        eg_atom_exec(hw, index, &args);
        adjusted = le16_to_cpu(args.v1.usPixelClock) * 10UL;
    } else if (frev == 1 && crev == 3) {
        args.v3.sInput.usPixelClock = cpu_to_le16(clockKHz / 10);
        args.v3.sInput.ucTransmitterID = c->EncObj & OBJECT_ID_MASK;
        args.v3.sInput.ucEncodeMode = EncoderMode(c);
        args.v3.sInput.ucDispPllConfig = c->Analog ? 0 : DISPPLL_CONFIG_COHERENT_MODE;
        eg_atom_exec(hw, index, &args);
        adjusted = le32_to_cpu(args.v3.sOutput.ulDispPllFreq) * 10UL;
        if (args.v3.sOutput.ucRefDiv) {
            pll->Flags |= EG_PLL_USE_FRAC_FB_DIV | EG_PLL_USE_REF_DIV;
            pll->RefDiv = args.v3.sOutput.ucRefDiv;
        }
        if (args.v3.sOutput.ucPostDiv) {
            pll->Flags |= EG_PLL_USE_FRAC_FB_DIV | EG_PLL_USE_POST_DIV;
            pll->PostDiv = args.v3.sOutput.ucPostDiv;
        }
    }
    return adjusted ? adjusted : clockKHz;
}

static ULONG ProgramPll(struct EgHw *hw, struct EgDisplay *d,
                        const struct EgConn *c, int crtc, int pll_id,
                        ULONG clockKHz)
{
    union {
        SET_PIXEL_CLOCK_PS_ALLOCATION base;
        PIXEL_CLOCK_PARAMETERS_V5 v5;
        PIXEL_CLOCK_PARAMETERS_V6 v6;
    } args;
    struct EgPll pll;
    ULONG adjusted, dot = 0, fb = 0, frac = 0, ref = 0, post = 0;
    UBYTE frev, crev;
    int index = GetIndexIntoMasterTable(COMMAND, SetPixelClock);

    memset(&pll, 0, sizeof(pll));
    pll.RefFreq = d->RefFreq;
    pll.PllOutMin = d->PllOutMin;
    pll.PllOutMax = d->PllOutMax;
    pll.MinRefDiv = 2;
    pll.MaxRefDiv = 0x3ff;
    pll.MinPostDiv = 2;
    pll.MaxPostDiv = 0x7f;
    pll.MinFbDiv = 4;
    pll.MaxFbDiv = 0x7ff;
    pll.Flags = clockKHz > 200000 ? 0 : EG_PLL_PREFER_LOW_REF_DIV;
    if (clockKHz > 165000)
        pll.Flags |= EG_PLL_USE_FRAC_FB_DIV;
    adjusted = AdjustPll(hw, c, clockKHz, &pll);
    eg_pll_compute(&pll, adjusted, &dot, &fb, &frac, &ref, &post);
    eg_log(hw, "disp: pixel clock %lu kHz (adjusted %lu): fb %lu.%lu ref %lu "
           "post %lu -> %lu kHz\n", (unsigned long)clockKHz,
           (unsigned long)adjusted, (unsigned long)fb, (unsigned long)frac,
           (unsigned long)ref, (unsigned long)post, (unsigned long)dot * 10);

    if (!eg_atom_has_cmd(hw, index, &frev, &crev))
        return 0;
    memset(&args, 0, sizeof(args));
    if (frev == 1 && crev == 5) {
        args.v5.ucCRTC = (UCHAR)crtc;
        args.v5.usPixelClock = cpu_to_le16(clockKHz / 10);
        args.v5.ucRefDiv = (UCHAR)ref;
        args.v5.usFbDiv = cpu_to_le16(fb);
        args.v5.ulFbDivDecFrac = cpu_to_le32(frac * 100000UL);
        args.v5.ucPostDiv = (UCHAR)post;
        args.v5.ucMiscInfo = 0;
        args.v5.ucTransmitterID = c->EncObj & OBJECT_ID_MASK;
        args.v5.ucEncoderMode = EncoderMode(c);
        args.v5.ucPpll = (UCHAR)pll_id;
    } else if (frev == 1 && crev == 6) {
        args.v6.ulDispEngClkFreq = cpu_to_le32(((ULONG)crtc << 24) | (clockKHz / 10));
        args.v6.ucRefDiv = (UCHAR)ref;
        args.v6.usFbDiv = cpu_to_le16(fb);
        args.v6.ulFbDivDecFrac = cpu_to_le32(frac * 100000UL);
        args.v6.ucPostDiv = (UCHAR)post;
        args.v6.ucTransmitterID = c->EncObj & OBJECT_ID_MASK;
        args.v6.ucEncoderMode = EncoderMode(c);
        args.v6.ucPpll = (UCHAR)pll_id;
    } else {
        eg_log(hw, "disp: SetPixelClock %u.%u not supported\n", frev, crev);
        return 0;
    }
    eg_atom_exec(hw, index, &args);
    return dot * 10;
}

static void DtdTiming(struct EgHw *hw, int crtc, const struct EgTiming *t)
{
    SET_CRTC_USING_DTD_TIMING_PARAMETERS args;
    UWORD misc = 0;

    memset(&args, 0, sizeof(args));
    args.usH_Size = cpu_to_le16(t->HDisp);
    args.usH_Blanking_Time = cpu_to_le16(t->HTotal - t->HDisp);
    args.usV_Size = cpu_to_le16(t->VDisp);
    args.usV_Blanking_Time = cpu_to_le16(t->VTotal - t->VDisp);
    args.usH_SyncOffset = cpu_to_le16(t->HSyncStart - t->HDisp);
    args.usH_SyncWidth = cpu_to_le16(t->HSyncEnd - t->HSyncStart);
    args.usV_SyncOffset = cpu_to_le16(t->VSyncStart - t->VDisp);
    args.usV_SyncWidth = cpu_to_le16(t->VSyncEnd - t->VSyncStart);
    if (t->Flags & EG_SYNC_NV)
        misc |= ATOM_VSYNC_POLARITY;
    if (t->Flags & EG_SYNC_NH)
        misc |= ATOM_HSYNC_POLARITY;
    if (t->Flags & EG_DBLSCAN)
        misc |= ATOM_H_REPLICATIONBY2 | ATOM_V_REPLICATIONBY2;
    args.susModeMiscInfo.usAccess = cpu_to_le16(misc);
    args.ucCRTC = (UCHAR)crtc;
    eg_atom_exec(hw, GetIndexIntoMasterTable(COMMAND, SetCRTC_UsingDTDTiming), &args);
}

static void OverscanScaler(struct EgHw *hw, int crtc)
{
    SET_CRTC_OVERSCAN_PS_ALLOCATION o;
    ENABLE_SCALER_PS_ALLOCATION s;

    memset(&o, 0, sizeof(o));
    o.ucCRTC = (UCHAR)crtc;
    eg_atom_exec(hw, GetIndexIntoMasterTable(COMMAND, SetCRTC_OverScan), &o);
    memset(&s, 0, sizeof(s));
    s.ucScaler = (UCHAR)crtc;
    s.ucEnable = ATOM_SCALER_DISABLE;
    eg_atom_exec(hw, GetIndexIntoMasterTable(COMMAND, EnableScaler), &s);
}

/* line buffer: whole buffer for the CRTC (its pair partner is off), display
 * requests always high priority (only one display, light engine load) */
static void Arbitration(struct EgHw *hw, int crtc, const struct EgTiming *t)
{
    ULONG off = eg_crtc_offsets[crtc];
    ULONG pipe = crtc * 16;
    ULONG line_ns = t->ClockKHz ? (ULONG)t->HTotal * 1000000UL / t->ClockKHz : 65535;
    ULONG arb;

    if (line_ns > 65535)
        line_ns = 65535;
    eg_wr32(hw, DC_LB_MEMORY_SPLIT + off, (crtc & 1) ? 6 : 2);
    arb = eg_rd32(hw, PIPE0_ARBITRATION_CONTROL3 + pipe);
    eg_wr32(hw, PIPE0_ARBITRATION_CONTROL3 + pipe, (arb & ~(3UL << 16)) | (1UL << 16));
    eg_wr32(hw, PIPE0_LATENCY_CONTROL + pipe, (line_ns / 2) | (line_ns << 16));
    eg_wr32(hw, PIPE0_ARBITRATION_CONTROL3 + pipe, (arb & ~(3UL << 16)) | (2UL << 16));
    eg_wr32(hw, PIPE0_LATENCY_CONTROL + pipe, (line_ns / 2) | (line_ns << 16));
    eg_wr32(hw, PIPE0_ARBITRATION_CONTROL3 + pipe, arb);
    eg_wr32(hw, PRIORITY_A_CNT + off, PRIORITY_ALWAYS_ON);
    eg_wr32(hw, PRIORITY_B_CNT + off, PRIORITY_ALWAYS_ON);
}

/* ---- scanout ---------------------------------------------------------------- */

void eg_scanout(struct EgHw *hw, int crtc, ULONG base, ULONG pitch, ULONG fmt,
                UWORD width, UWORD height)
{
    ULONG off = eg_crtc_offsets[crtc];
    ULONG ctl, swap = EG_GRPH_ENDIAN_SWAP(EG_GRPH_ENDIAN_NONE);
    ULONG addr = hw->VramGpuBase + base;
    /* the surface address has 256-byte granularity: the rest becomes the
     * viewport x start (4-pixel granularity, Linux dce4_crtc_do_set_base) */
    ULONG xstart = ((addr & 0xff) / eg_fmt_bpp(fmt)) & ~3UL;

    switch (fmt) {
    case EG_FMT_CLUT8:
    default:
        ctl = EG_GRPH_DEPTH(0) | EG_GRPH_FORMAT(0);
        break;
    case EG_FMT_RGB565_BE:
        ctl = EG_GRPH_DEPTH(1) | EG_GRPH_FORMAT(1);
        swap = EG_GRPH_ENDIAN_SWAP(EG_GRPH_ENDIAN_8IN16);
        break;
    case EG_FMT_RGB555_BE:
        ctl = EG_GRPH_DEPTH(1) | EG_GRPH_FORMAT(0);
        swap = EG_GRPH_ENDIAN_SWAP(EG_GRPH_ENDIAN_8IN16);
        break;
    case EG_FMT_ARGB8888_BE:
        ctl = EG_GRPH_DEPTH(2) | EG_GRPH_FORMAT(0);
        swap = EG_GRPH_ENDIAN_SWAP(EG_GRPH_ENDIAN_8IN32);
        break;
    case EG_FMT_RGB565_LE:
        ctl = EG_GRPH_DEPTH(1) | EG_GRPH_FORMAT(1);
        break;
    case EG_FMT_RGB555_LE:
        ctl = EG_GRPH_DEPTH(1) | EG_GRPH_FORMAT(0);
        break;
    case EG_FMT_BGRA8888_LE:
        ctl = EG_GRPH_DEPTH(2) | EG_GRPH_FORMAT(0);
        break;
    }
    ctl |= EG_GRPH_ARRAY_MODE(0); /* linear general */

    if (crtc < 4)
        eg_wr32(hw, VgaControl[crtc], 0);
    eg_wr32(hw, EVERGREEN_GRPH_UPDATE + off, EG_GRPH_UPDATE_LOCK);
    eg_wr32(hw, EVERGREEN_GRPH_FLIP_CONTROL + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS_HIGH + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_PRIMARY_SURFACE_ADDRESS + off, addr & 0xffffff00UL);
    eg_wr32(hw, EVERGREEN_GRPH_SECONDARY_SURFACE_ADDRESS + off, addr & 0xffffff00UL);
    eg_wr32(hw, EVERGREEN_GRPH_CONTROL + off, ctl);
    eg_wr32(hw, EVERGREEN_GRPH_SWAP_CONTROL + off, swap);
    eg_wr32(hw, EVERGREEN_GRPH_LUT_10BIT_BYPASS_CONTROL + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_SURFACE_OFFSET_X + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_SURFACE_OFFSET_Y + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_X_START + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_Y_START + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_X_END + off, pitch < 16384 ? pitch : 16383);
    eg_wr32(hw, EVERGREEN_GRPH_Y_END + off, height);
    eg_wr32(hw, EVERGREEN_GRPH_PITCH + off, pitch);
    eg_wr32(hw, EVERGREEN_GRPH_ENABLE + off, 1);
    eg_wr32(hw, EVERGREEN_DESKTOP_HEIGHT + off, height);
    eg_wr32(hw, EVERGREEN_VIEWPORT_START + off, xstart << 16);
    eg_wr32(hw, EVERGREEN_VIEWPORT_SIZE + off,
            ((ULONG)width << 16) | ((height + 1) & ~1UL));
    eg_wr32(hw, EVERGREEN_MASTER_UPDATE_MODE + off, 0);
    eg_wr32(hw, EVERGREEN_GRPH_UPDATE + off, 0);
}

/* ---- palette ------------------------------------------------------------ */

static void LutPrepare(struct EgHw *hw, ULONG off)
{
    eg_wr32(hw, EVERGREEN_DC_LUT_CONTROL + off, 0);
    eg_wr32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_BLUE + off, 0);
    eg_wr32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_GREEN + off, 0);
    eg_wr32(hw, EVERGREEN_DC_LUT_BLACK_OFFSET_RED + off, 0);
    eg_wr32(hw, EVERGREEN_DC_LUT_WHITE_OFFSET_BLUE + off, 0xffff);
    eg_wr32(hw, EVERGREEN_DC_LUT_WHITE_OFFSET_GREEN + off, 0xffff);
    eg_wr32(hw, EVERGREEN_DC_LUT_WHITE_OFFSET_RED + off, 0xffff);
    eg_wr32(hw, EVERGREEN_DC_LUT_RW_MODE + off, 0);
    eg_wr32(hw, EVERGREEN_DC_LUT_WRITE_EN_MASK + off, 7);
}

void eg_lut_set(struct EgHw *hw, int crtc, int first, int count, const UBYTE *rgb)
{
    ULONG off = eg_crtc_offsets[crtc];
    int i;

    LutPrepare(hw, off);
    eg_wr32(hw, EVERGREEN_DC_LUT_RW_INDEX + off, (ULONG)first);
    for (i = 0; i < count; ++i, rgb += 3) {
        /* 10-bit components: replicate the top bits */
        ULONG r = ((ULONG)rgb[0] << 2) | (rgb[0] >> 6);
        ULONG g = ((ULONG)rgb[1] << 2) | (rgb[1] >> 6);
        ULONG b = ((ULONG)rgb[2] << 2) | (rgb[2] >> 6);
        eg_fast_wr32(hw, EVERGREEN_DC_LUT_30_COLOR + off, (r << 20) | (g << 10) | b);
    }
}

void eg_lut_linear(struct EgHw *hw, int crtc)
{
    ULONG off = eg_crtc_offsets[crtc];
    ULONG i;

    LutPrepare(hw, off);
    eg_wr32(hw, EVERGREEN_DC_LUT_RW_INDEX + off, 0);
    for (i = 0; i < 256; ++i) {
        ULONG v = (i << 2) | (i >> 6);
        eg_fast_wr32(hw, EVERGREEN_DC_LUT_30_COLOR + off, (v << 20) | (v << 10) | v);
    }
}

/* ---- vertical blank ------------------------------------------------------- */

BOOL eg_in_vblank(struct EgHw *hw, int crtc)
{
    return (eg_fast_rd32(hw, EVERGREEN_CRTC_STATUS + eg_crtc_offsets[crtc]) &
            EG_CRTC_V_BLANK) != 0;
}

ULONG eg_vpos(struct EgHw *hw, int crtc)
{
    return eg_fast_rd32(hw, EVERGREEN_CRTC_STATUS_POSITION + eg_crtc_offsets[crtc]) & 0x1fff;
}

ULONG eg_frame_count(struct EgHw *hw, int crtc)
{
    return eg_fast_rd32(hw, EVERGREEN_CRTC_STATUS_FRAME_COUNT + eg_crtc_offsets[crtc]);
}

BOOL eg_wait_vblank(struct EgHw *hw, int crtc)
{
    ULONG i;

    if (!(eg_fast_rd32(hw, EVERGREEN_CRTC_CONTROL + eg_crtc_offsets[crtc]) &
          EG_CRTC_MASTER_EN))
        return FALSE;
    /* leave a current blank, then wait for the next; ~50 ms worst case */
    for (i = 0; i < 20000 && eg_in_vblank(hw, crtc); ++i)
        ;
    for (i = 0; i < 40000; ++i)
        if (eg_in_vblank(hw, crtc))
            return TRUE;
    return FALSE;
}

/* ---- connectors / HPD ------------------------------------------------------ */

BOOL eg_conn_sensed(struct EgHw *hw, struct EgDisplay *d, int conn)
{
    const struct EgConn *c;
    ULONG hpd;

    if (conn < 0 || conn >= d->NumConn)
        return FALSE;
    c = &d->Conn[conn];
    if (c->Hpd) {
        hpd = (ULONG)(c->Hpd - 1) * EG_HPD_STRIDE;
        eg_wr32(hw, DC_HPD1_CONTROL + hpd, DC_HPDx_TIMERS | DC_HPDx_EN);
        eg_delay(hw, 1000);
        return (eg_rd32(hw, DC_HPD1_INT_STATUS + hpd) & DC_HPDx_SENSE) != 0;
    }
    if (c->Ddc.Valid) {
        UBYTE edid[128];
        return eg_ddc_read(hw, &c->Ddc, 0, edid);
    }
    return FALSE;
}

/* ---- init / mode set ---------------------------------------------------- */

BOOL eg_disp_init(struct EgHw *hw, struct EgDisplay *d)
{
    ULONG s2, s6;
    int i;

    memset(d, 0, sizeof(*d));
    d->ActiveConn = -1;
    if (!hw->Atom || !ClockInfo(hw, d) || !ObjectTable(hw, d))
        return FALSE;

    /* Linux radeon_atom_initialize_bios_scratch_regs */
    s2 = eg_rd32(hw, R600_BIOS_2_SCRATCH);
    s6 = eg_rd32(hw, R600_BIOS_6_SCRATCH);
    s2 &= ~ATOM_S2_VRI_BRIGHT_ENABLE;
    s6 |= ATOM_S6_ACC_BLOCK_DISPLAY_SWITCH;
    s2 &= ~ATOM_S2_DEVICE_DPMS_STATE;
    eg_wr32(hw, R600_BIOS_2_SCRATCH, s2);
    eg_wr32(hw, R600_BIOS_6_SCRATCH, s6);

    /* display engine clock (DCPLL) */
    DispEngPll(hw, d->DispClk);

    /* all CRTCs off, digital transmitters initialised */
    for (i = 0; i < EG_NUM_CRTC; ++i) {
        if (eg_rd32(hw, EVERGREEN_CRTC_CONTROL + eg_crtc_offsets[i]) & EG_CRTC_MASTER_EN)
            CrtcPower(hw, i, FALSE);
    }
    for (i = 0; i < d->NumConn; ++i)
        if (IsDig(d->Conn[i].EncObj)) {
            Transmitter(hw, &d->Conn[i], ATOM_TRANSMITTER_ACTION_INIT, 0, 0);
            d->DigInit = 1;
        }
    return TRUE;
}

BOOL eg_mode_set(struct EgHw *hw, struct EgDisplay *d, int crtc, int conn,
                 const struct EgTiming *t, ULONG base, ULONG pitch, ULONG fmt,
                 BOOL enable)
{
    const struct EgConn *c;
    int pll = crtc == 0 ? ATOM_PPLL1 : ATOM_PPLL2;
    ULONG got;

    if (conn < 0 || conn >= d->NumConn || crtc < 0 || crtc > 1)
        return FALSE;
    c = &d->Conn[conn];
    if (!t->ClockKHz || t->ClockKHz / 10 > d->MaxPixelClock ||
        t->HTotal <= t->HDisp || t->VTotal <= t->VDisp)
        return FALSE;

    /* switch off a different active output first */
    if (d->ActiveConn >= 0 && d->ActiveConn != conn)
        EncoderDpms(hw, &d->Conn[(int)d->ActiveConn], FALSE, d->PixelClock, pll);

    /* crtc prepare */
    LockCrtc(hw, crtc, ATOM_ENABLE);
    CrtcPower(hw, crtc, FALSE);
    /* encoder prepare / mode set */
    CrtcSource(hw, c, crtc);
    if (!c->Analog)
        eg_wr32(hw, FMT_BIT_DEPTH_CONTROL + eg_crtc_offsets[crtc], 0);
    EncoderDpms(hw, c, FALSE, t->ClockKHz, pll);
    if (c->Analog)
        DacSetup(hw, c, ATOM_ENABLE, t->ClockKHz);
    /* crtc mode set */
    got = ProgramPll(hw, d, c, crtc, pll, t->ClockKHz);
    DtdTiming(hw, crtc, t);
    eg_scanout(hw, crtc, base, pitch, fmt, t->HDisp, t->VDisp);
    OverscanScaler(hw, crtc);
    Arbitration(hw, crtc, t);
    if (fmt == EG_FMT_CLUT8)
        ;   /* the caller loads its palette */
    else
        eg_lut_linear(hw, crtc);

    d->ActiveConn = (BYTE)conn;
    d->ActiveCrtc = (BYTE)crtc;
    d->PixelClock = t->ClockKHz;
    if (enable) {
        EncoderDpms(hw, c, TRUE, t->ClockKHz, pll);
        CrtcPower(hw, crtc, TRUE);
        d->On = 1;
    } else
        d->On = 0;
    LockCrtc(hw, crtc, ATOM_DISABLE);
    return got != 0;
}

void eg_dpms(struct EgHw *hw, struct EgDisplay *d, BOOL on)
{
    int crtc = d->ActiveCrtc;
    int pll = crtc == 0 ? ATOM_PPLL1 : ATOM_PPLL2;

    if (d->ActiveConn < 0 || (d->On != 0) == (on != 0))
        return;
    if (on) {
        EncoderDpms(hw, &d->Conn[(int)d->ActiveConn], TRUE, d->PixelClock, pll);
        CrtcPower(hw, crtc, TRUE);
    } else {
        CrtcPower(hw, crtc, FALSE);
        EncoderDpms(hw, &d->Conn[(int)d->ActiveConn], FALSE, d->PixelClock, pll);
    }
    d->On = on ? 1 : 0;
}
