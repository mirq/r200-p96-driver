#include <devices/timer.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <hardware/byteswap.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>

#include "r200_microcode.h"
#include "radeon9200.h"
#include "radeon_regs.h"
#include "prometheus_api.h"

#define CP_RING_SIZE          (1024UL * 1024UL)
#define CP_RING_DWORDS        (CP_RING_SIZE / sizeof(ULONG))
#define CP_RING_MASK          (CP_RING_DWORDS - 1UL)
#define CP_RING_ALIGNMENT     16UL
#define CP_MAX_COMMAND_DWORDS 64UL
#define CP_FENCE_DWORDS       6UL
#define CP_TIMEOUT_POLLS      100000UL
#define CP_MAX_FENCE_WAIT_MS  60000UL
/* Ring-space and fence waits distinguish "the CP is consuming the ring"
 * from "the ring is stuck": every read-pointer advance resets the stall
 * budget (CP_STALL_POLLS reads with a static pointer), and the whole
 * wait is capped by an EClock deadline (CP_RING_WAIT_MS) so a dead
 * command processor still recovers in bounded time regardless of how
 * expensive a single register read is on this bus. */
#define CP_STALL_POLLS        20000UL
#define CP_RING_WAIT_MS       1000UL
/* Progress and deadline checks are sampled at this poll stride:
 * the contended loop must cost the same single register read plus
 * DelayUs(1) as the original code, or the polling itself becomes
 * the stall (measured: per-poll EClock reads cost up to 46% of
 * frame rate at 2031 submissions per 600-frame run). */
#define CP_PROGRESS_EVERY     16UL

#define CP_RB_CNTL_VALUE \
    (17UL | (9UL << 8) | (1UL << 18) | RADEON_RB_NO_UPDATE)
#define CP_TEST_BEFORE         0xcafedeadUL
#define CP_TEST_AFTER          0xdeadbeefUL
#define CP_CACHE_FLUSH_ALL     0x0000000fUL

#ifdef DEBUG
#define CP_DEBUG_MAX_DWORDS 4096UL
#endif

struct RadeonCpState {
    APTR RingMemory;
    ULONG RingGpuAddress;
    ULONG WritePointer;
    ULONG PendingFence;
    /* Interface-19 fence coalescing: submissions made without a fence since
     * the last fenced one. The 2D engine transition (SynchronizeEngine) must
     * not touch the shared engine baseline while these are still being
     * fetched by the CP, because the per-dispatch fence used to provide that
     * mutual exclusion. RadeonCpWait() covers them when a later fence exists;
     * RadeonCpWaitDrained() covers the fence-less tail by polling RB_RPTR. */
    ULONG PendingUnfenced;
    ULONG NextFence;
    ULONG SavedBusCntl;
    ULONG EClockRate;
    UWORD SavedCommand;
    UBYTE Ready;
    UBYTE BusConfigured;
    UBYTE TimerOpen;
    UBYTE PrimeBusy;
    struct MsgPort TimerPort;
    struct timerequest TimerRequest;
    UBYTE StagingStorage[CP_MAX_COMMAND_DWORDS * sizeof(ULONG) + 7UL];
#ifdef DEBUG
    ULONG *DebugStaging;
    ULONG DebugSequence;
#endif
};

static BOOL CpOpenTimer(struct ExecBase *SysBase,
                        struct RadeonCpState *state)
{
    struct EClockVal value;
    struct Device *TimerBase;

    state->TimerPort.mp_Node.ln_Type = NT_MSGPORT;
    state->TimerPort.mp_Flags = PA_IGNORE;
    state->TimerPort.mp_MsgList.lh_Head =
        (struct Node *)&state->TimerPort.mp_MsgList.lh_Tail;
    state->TimerPort.mp_MsgList.lh_Tail = NULL;
    state->TimerPort.mp_MsgList.lh_TailPred =
        (struct Node *)&state->TimerPort.mp_MsgList.lh_Head;
    state->TimerRequest.tr_node.io_Message.mn_Node.ln_Type = NT_MESSAGE;
    state->TimerRequest.tr_node.io_Message.mn_ReplyPort = &state->TimerPort;
    state->TimerRequest.tr_node.io_Message.mn_Length =
        sizeof(state->TimerRequest);
    if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_ECLOCK,
                   (struct IORequest *)&state->TimerRequest, 0))
        return FALSE;
    state->TimerOpen = TRUE;
    TimerBase = state->TimerRequest.tr_node.io_Device;
    state->EClockRate = ReadEClock(&value);
    return state->EClockRate != 0;
}

static ULONG CpClock(struct RadeonCpState *state)
{
    struct EClockVal value;
    struct Device *TimerBase = state->TimerRequest.tr_node.io_Device;

    ReadEClock(&value);
    return value.ev_lo;
}

/* EClock ticks for `ms`, the conversion RadeonCpWaitFence uses. */
static ULONG CpWaitTicks(struct RadeonCpState *state, ULONG ms)
{
    return (state->EClockRate / 1000UL) * ms +
           ((state->EClockRate % 1000UL) * ms) / 1000UL;
}

static BOOL CpWaitGuiIdle(struct BoardInfo *bi)
{
    ULONG count;

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if ((RadeonRead32(bi, RADEON_RBBM_STATUS) &
             RADEON_RBBM_FIFOCNT_MASK) >= 64UL)
            break;
        RadeonDelayUs(1);
    }
    if (count == CP_TIMEOUT_POLLS)
        return FALSE;

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if (!(RadeonRead32(bi, RADEON_RBBM_STATUS) &
              RADEON_RBBM_ACTIVE))
            return TRUE;
        RadeonDelayUs(1);
    }
    return FALSE;
}

static BOOL CpReset(struct BoardInfo *bi)
{
    ULONG reset;
    ULONG count;

    if (!RadeonWrite32(bi, RADEON_CP_CSQ_MODE, 0) ||
        !RadeonWrite32(bi, RADEON_CP_CSQ_CNTL, 0))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_CP_CSQ_CNTL);

    reset = RadeonRead32(bi, RADEON_RBBM_SOFT_RESET);
    if (!RadeonWrite32(bi, RADEON_RBBM_SOFT_RESET,
                       reset | RADEON_SOFT_RESET_CP))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_RBBM_SOFT_RESET);
    RadeonDelayUs(200);
    if (!RadeonWrite32(bi, RADEON_RBBM_SOFT_RESET,
                       reset & ~RADEON_SOFT_RESET_CP))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_RBBM_SOFT_RESET);
    RadeonDelayUs(1000);

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if (!(RadeonRead32(bi, RADEON_RBBM_STATUS) &
              RADEON_CP_CMDSTRM_BUSY))
            return TRUE;
        RadeonDelayUs(1);
    }
    return FALSE;
}

/*
 * An optional CP microcode from DEVS:Radeon9200.microcode (256 pairs of
 * big-endian longs, DATAL first), loaded instead of the built-in R200 one
 * when it is one known to run the MPEG-2 iDCT/motion compensation packet
 * (PACKET3 0x31): the built-in Linux one patched by the RadeonMicrocode tool
 * (a write of CP register 0x679 at four places in the motion-compensation
 * code), or Mac OS X 10.4.11's (ATIRadeon8500.kext, the user's own copy,
 * extracted by the same tool). Neither file is distributed. Any other file
 * is ignored -- a microcode that does not handle 0x31 stalls the CP until a
 * reboot when a client sends one.
 * Read once, from a process (the card's first start-up); every later load
 * (recovery) uses the copy. RadeonCpHasIdct() reports whether it is in.
 */
#define CP_EXT_FILE   "DEVS:Radeon9200.microcode"
static const ULONG CpKnownIdctCrc[] = {
    0xAC992B66UL,   /* linux-firmware R200_cp.bin, patched by RadeonMicrocode */
    0x51034AC9UL,   /* Mac OS X 10.4.11, ATIRadeon8500.kext __data+0x3905C */
};
static ULONG CpExternal[RADEON_R200_CP_MICROCODE_COUNT][2];
static BOOL CpExternalTried;
static BOOL CpExternalLoaded;

static ULONG CpCrc32(const UBYTE *p, ULONG n)
{
    ULONG crc = 0xFFFFFFFFUL;
    while (n--) {
        ULONG bit;
        crc ^= *p++;
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
    }
    return ~crc;
}

static void CpTryExternal(struct ExecBase *SysBase)
{
    struct Library *DOSBase;
    struct Task *self;
    BPTR file;
    LONG got;
    UBYTE extra;
    ULONG crc, i;

    if (CpExternalTried)
        return;
    self = FindTask(NULL);
    if (!self || self->tc_Node.ln_Type != NT_PROCESS)
        return;                         /* no DOS here: try at a later load */
    CpExternalTried = TRUE;
    DOSBase = OpenLibrary((CONST_STRPTR)"dos.library", 36);
    if (!DOSBase)
        return;
    file = Open((CONST_STRPTR)CP_EXT_FILE, MODE_OLDFILE);
    if (file) {
        got = Read(file, CpExternal, sizeof(CpExternal));
        if (got == (LONG)sizeof(CpExternal) && Read(file, &extra, 1) == 0) {
            crc = CpCrc32((const UBYTE *)CpExternal, sizeof(CpExternal));
            for (i = 0; i < sizeof(CpKnownIdctCrc) / sizeof(CpKnownIdctCrc[0]); ++i)
                if (crc == CpKnownIdctCrc[i])
                    CpExternalLoaded = TRUE;
        }
        Close(file);
    }
    CloseLibrary(DOSBase);
}

BOOL RadeonCpHasIdct(void)
{
    return CpExternalLoaded;
}

static BOOL CpLoadMicrocode(struct BoardInfo *bi)
{
    ULONG index;
    struct ExecBase *SysBase = bi ? bi->ExecBase : NULL;
    const ULONG (*table)[2] = RadeonR200CpMicrocode;

    if (SysBase)
        CpTryExternal(SysBase);
    if (CpExternalLoaded)
        table = (const ULONG (*)[2])CpExternal;

    if (!CpWaitGuiIdle(bi) ||
        !RadeonWrite32(bi, RADEON_CP_ME_RAM_ADDR, 0))
        return FALSE;

    for (index = 0; index < RADEON_R200_CP_MICROCODE_COUNT; ++index) {
        if (!RadeonWrite32(bi, RADEON_CP_ME_RAM_DATAH, table[index][1]) ||
            !RadeonWrite32(bi, RADEON_CP_ME_RAM_DATAL, table[index][0]))
            return FALSE;
    }
    return TRUE;
}

/* Reserve ring space. RB_RPTR advancing proves the CP is consuming the
 * ring: that is back-pressure, not death. Each advance resets the stall
 * budget and the whole wait is capped by an EClock deadline (as in
 * RadeonCpWaitFence), so a legitimately long GPU-bound frame delays
 * submission instead of triggering full recovery and losing the session.
 * A read pointer that stops moving for CP_STALL_POLLS reads is treated as
 * a hung command processor. Without an open timer only the stall budget
 * applies. */
/* Reserve ring space. RB_RPTR advancing proves the CP is consuming the
 * ring: that is back-pressure, not death. Progress resets the stall budget
 * and the whole wait is capped by an EClock deadline (as in
 * RadeonCpWaitFence), so a legitimately long GPU-bound frame delays
 * submission instead of triggering full recovery and losing the session.
 * A read pointer that stops moving for CP_STALL_POLLS polls is treated as
 * a hung command processor. Both progress and deadline are sampled every
 * CP_PROGRESS_EVERY-th poll: the contended loop itself must stay as cheap
 * as the original single-read poll. */
static BOOL CpReserve(struct BoardInfo *bi,
                      struct RadeonCpState *state, ULONG dwords)
{
    ULONG lastReadPointer;
    ULONG deadline = 0;
    ULONG stall = 0;
    ULONG polls = 0;
    ULONG readPointer;

    if (state->TimerOpen && state->EClockRate)
        deadline = CpClock(state) + CpWaitTicks(state, CP_RING_WAIT_MS);
    lastReadPointer = RadeonRead32(bi, RADEON_CP_RB_RPTR) & CP_RING_MASK;
    for (;;) {
        readPointer = RadeonRead32(bi, RADEON_CP_RB_RPTR) & CP_RING_MASK;
        if (((readPointer - state->WritePointer - 1UL) & CP_RING_MASK) >= dwords)
            return TRUE;
        if (readPointer != lastReadPointer)
            lastReadPointer = readPointer;
        else if (++stall >= CP_STALL_POLLS)
            return FALSE;
        if (++polls >= CP_PROGRESS_EVERY) {
            polls = 0;
            if (deadline && (LONG)(CpClock(state) - deadline) >= 0)
                return FALSE;
        }
        RadeonDelayUs(1);
    }
}

static BOOL CpCommit(struct BoardInfo *bi, struct RadeonCpState *state,
                     const ULONG *commands, ULONG commandCount)
{
    ULONG stagingAddress;
    ULONG *staging;
    ULONG paddedCount;
    ULONG firstCount;
    ULONG remainingCount;
    ULONG newWritePointer;
    ULONG lastIndex;
    ULONG expectedLast;
    ULONG index;
    volatile ULONG *ring;

    if (!state || !state->Ready || !commands || !commandCount ||
        commandCount > CP_MAX_COMMAND_DWORDS)
        return FALSE;
    if (commandCount > ~0UL - (CP_RING_ALIGNMENT - 1UL))
        return FALSE;
    paddedCount = (commandCount + CP_RING_ALIGNMENT - 1UL) &
                  ~(CP_RING_ALIGNMENT - 1UL);
    if (!paddedCount || paddedCount >= CP_RING_DWORDS ||
        !CpReserve(bi, state, paddedCount))
        return FALSE;

    stagingAddress = ((ULONG)state->StagingStorage + 7UL) & ~7UL;
    staging = (ULONG *)stagingAddress;
    for (index = 0; index < commandCount; ++index)
        staging[index] = SWAPLONG(commands[index]);
    for (; index < paddedCount; ++index)
        staging[index] = SWAPLONG(RADEON_CP_PACKET2);

    firstCount = CP_RING_DWORDS - state->WritePointer;
    if (firstCount > paddedCount)
        firstCount = paddedCount;
    ring = (volatile ULONG *)state->RingMemory;
    for (index = 0; index < firstCount; ++index)
        ring[state->WritePointer + index] = staging[index];
    remainingCount = paddedCount - firstCount;
    for (index = 0; index < remainingCount; ++index)
        ring[index] = staging[firstCount + index];

    lastIndex = (state->WritePointer + paddedCount - 1UL) & CP_RING_MASK;
    expectedLast = paddedCount == commandCount
                       ? commands[commandCount - 1UL]
                       : RADEON_CP_PACKET2;
    if (SWAPLONG(*(volatile ULONG *)((UBYTE *)state->RingMemory +
                                    lastIndex * sizeof(ULONG))) != expectedLast)
        return FALSE;

    newWritePointer = (state->WritePointer + paddedCount) & CP_RING_MASK;
    if (!RadeonWrite32(bi, RADEON_CP_RB_WPTR, newWritePointer))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_CP_RB_WPTR);
    state->WritePointer = newWritePointer;
    return TRUE;
}

static ULONG CpStreamDword(const ULONG *commands, ULONG commandCount,
                           ULONG index, BOOL addFence, ULONG sequence)
{
    static const ULONG fenceCommands[CP_FENCE_DWORDS - 1UL] = {
        RADEON_CP_PACKET0(RADEON_DSTCACHE_CTLSTAT, 0),
        CP_CACHE_FLUSH_ALL,
        RADEON_CP_PACKET0(RADEON_WAIT_UNTIL, 0),
        RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN |
            RADEON_WAIT_HOST_IDLECLEAN | RADEON_WAIT_DMA_GUI_IDLE,
        RADEON_CP_PACKET0(RADEON_SCRATCH_REG0, 0)
    };

    if (index < commandCount)
        return commands[index];
    index -= commandCount;
    if (addFence && index < CP_FENCE_DWORDS - 1UL)
        return fenceCommands[index];
    if (addFence && index == CP_FENCE_DWORDS - 1UL)
        return sequence;
    return RADEON_CP_PACKET2;
}

/*
 * Ring stores go through the VRAM aperture, whose per-dword write cost
 * dominates submission. Swap eight source longwords in registers and burst
 * them with movem, without a stack staging buffer. The caller's existing
 * final-dword readback still orders everything before the WPTR update.
 * Source commands and destination ring span must be disjoint.
 */
static void CpBurstCopySwapped(volatile ULONG *dst, const ULONG *src,
                               ULONG words)
{
    while (words >= 8UL) {
#if defined(__GNUC__) && defined(__m68k__)
        __asm__ __volatile__ (
            "movem.l (%1),%%d0-%%d7\n\t"
            "rol.w #8,%%d0\n\tswap %%d0\n\trol.w #8,%%d0\n\t"
            "rol.w #8,%%d1\n\tswap %%d1\n\trol.w #8,%%d1\n\t"
            "rol.w #8,%%d2\n\tswap %%d2\n\trol.w #8,%%d2\n\t"
            "rol.w #8,%%d3\n\tswap %%d3\n\trol.w #8,%%d3\n\t"
            "rol.w #8,%%d4\n\tswap %%d4\n\trol.w #8,%%d4\n\t"
            "rol.w #8,%%d5\n\tswap %%d5\n\trol.w #8,%%d5\n\t"
            "rol.w #8,%%d6\n\tswap %%d6\n\trol.w #8,%%d6\n\t"
            "rol.w #8,%%d7\n\tswap %%d7\n\trol.w #8,%%d7\n\t"
            "movem.l %%d0-%%d7,(%0)"
            :
            : "a" (dst), "a" (src)
            : "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7",
              "cc", "memory");
#else
        ULONG k;

        for (k = 0; k < 8UL; ++k)
            dst[k] = SWAPLONG(src[k]);
#endif
        dst += 8;
        src += 8;
        words -= 8;
    }
    while (words--) {
        *dst = SWAPLONG(*src);
        ++dst;
        ++src;
    }
}

static BOOL CpCommitStream(struct BoardInfo *bi,
                           struct RadeonCpState *state,
                           const ULONG *commands, ULONG commandCount,
                           BOOL addFence, ULONG sequence)
{
    ULONG streamCount = commandCount + (addFence ? CP_FENCE_DWORDS : 0UL);
    ULONG paddedCount;
    ULONG firstCount;
    ULONG remainingCount;
    ULONG newWritePointer;
    ULONG lastIndex;
    ULONG expectedLast;
    ULONG index;
    volatile ULONG *ring;

    if (!state || !state->Ready || !commands || !commandCount ||
        commandCount > RADEON3D_MAX_BATCH_DWORDS)
        return FALSE;
    paddedCount = (streamCount + CP_RING_ALIGNMENT - 1UL) &
                  ~(CP_RING_ALIGNMENT - 1UL);
    if (!paddedCount || paddedCount >= CP_RING_DWORDS ||
        !CpReserve(bi, state, paddedCount))
        return FALSE;

    firstCount = CP_RING_DWORDS - state->WritePointer;
    if (firstCount > paddedCount)
        firstCount = paddedCount;
    remainingCount = paddedCount - firstCount;
    ring = (volatile ULONG *)state->RingMemory;
    /* Segment A: WritePointer .. end of ring. The command bulk moves as
     * movem bursts; the fence/padding tail (at most CP_FENCE_DWORDS plus
     * CP_RING_ALIGNMENT-1 dwords) stays on the per-dword path. */
    {
        volatile ULONG *dst = ring + state->WritePointer;
        ULONG data = firstCount < commandCount ? firstCount : commandCount;

        CpBurstCopySwapped(dst, commands, data);
        dst += data;
        for (index = data; index < firstCount; ++index, ++dst)
            *dst = SWAPLONG(CpStreamDword(commands, commandCount, index,
                                          addFence, sequence));
    }
    if (remainingCount) {
        volatile ULONG *dst = ring;
        ULONG base = firstCount;
        ULONG data = 0;

        if (base < commandCount) {
            data = commandCount - base;
            if (data > remainingCount)
                data = remainingCount;
            CpBurstCopySwapped(ring, commands + base, data);
        }
        dst += data;
        for (index = base + data; index < paddedCount; ++index, ++dst)
            *dst = SWAPLONG(CpStreamDword(commands, commandCount, index,
                                          addFence, sequence));
    }

    lastIndex = (state->WritePointer + paddedCount - 1UL) & CP_RING_MASK;
    expectedLast = CpStreamDword(commands, commandCount, paddedCount - 1UL,
                                 addFence, sequence);
    if (SWAPLONG(*(volatile ULONG *)((UBYTE *)state->RingMemory +
                                    lastIndex * sizeof(ULONG))) != expectedLast)
        return FALSE;

    newWritePointer = (state->WritePointer + paddedCount) & CP_RING_MASK;
    if (!RadeonWrite32(bi, RADEON_CP_RB_WPTR, newWritePointer))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_CP_RB_WPTR);
    state->WritePointer = newWritePointer;
    return TRUE;
}

#ifdef DEBUG

static ULONG CpDebugCommand(ULONG index, ULONG paddedCount, ULONG sequence)
{
    if (index < paddedCount - 2UL)
        return RADEON_CP_PACKET2;
    if (index == paddedCount - 2UL)
        return RADEON_CP_PACKET0(RADEON_SCRATCH_REG1, 0);
    if (index == paddedCount - 1UL)
        return sequence;
    return RADEON_CP_PACKET2;
}

static BOOL CpDebugCommitNoops(struct BoardInfo *bi,
                               struct RadeonCpState *state,
                               ULONG commandCount, BOOL direct,
                               ULONG sequence)
{
    ULONG paddedCount;
    ULONG firstCount;
    ULONG remainingCount;
    ULONG newWritePointer;
    ULONG lastIndex;
    ULONG expectedLast;
    ULONG index;
    volatile ULONG *ring;

    if (!state || !state->Ready || commandCount < 2UL ||
        commandCount > CP_DEBUG_MAX_DWORDS ||
        (!direct && !state->DebugStaging))
        return FALSE;
    paddedCount = (commandCount + CP_RING_ALIGNMENT - 1UL) &
                  ~(CP_RING_ALIGNMENT - 1UL);
    if (!paddedCount || paddedCount >= CP_RING_DWORDS ||
        !CpReserve(bi, state, paddedCount))
        return FALSE;

    firstCount = CP_RING_DWORDS - state->WritePointer;
    if (firstCount > paddedCount)
        firstCount = paddedCount;
    remainingCount = paddedCount - firstCount;
    ring = (volatile ULONG *)state->RingMemory;

    if (!direct) {
        for (index = 0; index < paddedCount; ++index)
            state->DebugStaging[index] =
                SWAPLONG(CpDebugCommand(index, paddedCount, sequence));
        for (index = 0; index < firstCount; ++index)
            ring[state->WritePointer + index] = state->DebugStaging[index];
        for (index = 0; index < remainingCount; ++index)
            ring[index] = state->DebugStaging[firstCount + index];
    } else {
        for (index = 0; index < firstCount; ++index)
            ring[state->WritePointer + index] =
                SWAPLONG(CpDebugCommand(index, paddedCount, sequence));
        for (index = 0; index < remainingCount; ++index)
            ring[index] = SWAPLONG(CpDebugCommand(
                firstCount + index, paddedCount, sequence));
    }

    lastIndex = (state->WritePointer + paddedCount - 1UL) & CP_RING_MASK;
    expectedLast = CpDebugCommand(paddedCount - 1UL, paddedCount, sequence);
    if (SWAPLONG(*(volatile ULONG *)((UBYTE *)state->RingMemory +
                                    lastIndex * sizeof(ULONG))) != expectedLast)
        return FALSE;

    newWritePointer = (state->WritePointer + paddedCount) & CP_RING_MASK;
    if (!RadeonWrite32(bi, RADEON_CP_RB_WPTR, newWritePointer))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_CP_RB_WPTR);
    state->WritePointer = newWritePointer;
    return TRUE;
}

BOOL RadeonCpDebugSubmitNoops(struct BoardInfo *bi, ULONG commandCount,
                               BOOL direct)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG sequence;
    ULONG count;

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    state = data->CpState;
    if (!direct && !state->DebugStaging)
        return FALSE;
    sequence = ++state->DebugSequence;
    if (!sequence)
        sequence = ++state->DebugSequence;
    if (!CpDebugCommitNoops(bi, state, commandCount, direct, sequence)) {
        RadeonCpAbort(bi);
        return FALSE;
    }

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if (RadeonRead32(bi, RADEON_SCRATCH_REG1) == sequence)
            return TRUE;
        RadeonDelayUs(1);
    }
    RadeonCpAbort(bi);
    return FALSE;
}

static BOOL CpDebugWaitDrained(struct BoardInfo *bi,
                               struct RadeonCpState *state)
{
    ULONG count;

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if ((RadeonRead32(bi, RADEON_CP_RB_RPTR) & CP_RING_MASK) ==
            state->WritePointer)
            return TRUE;
        RadeonDelayUs(1);
    }
    return FALSE;
}

BOOL RadeonCpDebugRunTests(struct BoardInfo *bi,
                           struct RadeonCpDebugResult *result)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG command = RADEON_CP_PACKET2;
    ULONG remaining;
    ULONG crossingCount;
    ULONG futureFence;
    ULONG start;

    if (!data || !data->CpState || !data->CpState->Ready || !result)
        return FALSE;
    state = data->CpState;

    if (!RadeonCpSubmit(bi, &command, 1UL))
        goto fail;
    result->FirstFence = state->PendingFence;
    if (!RadeonCpSubmit(bi, &command, 1UL))
        goto fail;
    result->SecondFence = state->PendingFence;
    if (!result->FirstFence || !result->SecondFence ||
        result->FirstFence == result->SecondFence ||
        !RadeonCpWait(bi) ||
        RadeonRead32(bi, RADEON_SCRATCH_REG0) != result->SecondFence)
        goto fail;
    result->FenceOrderSuccess = TRUE;

    futureFence = RadeonRead32(bi, RADEON_SCRATCH_REG0) + 0x40000000UL;
    if (!futureFence)
        futureFence = 1;
    start = CpClock(state);
    result->FenceZeroPollSuccess =
        !RadeonCpWaitFence(bi, futureFence, 0);
    result->FenceZeroPollTicks = CpClock(state) - start;
    start = CpClock(state);
    result->FenceTimeoutSuccess =
        !RadeonCpWaitFence(bi, futureFence, 20UL);
    result->FenceTimeoutTicks = CpClock(state) - start;
    if (!result->FenceZeroPollSuccess || !result->FenceTimeoutSuccess)
        goto fail;

    if (!CpDebugWaitDrained(bi, state))
        goto fail;
    result->NearFullSuccess =
        CpReserve(bi, state, CP_RING_DWORDS - 1UL);
    result->ReserveTimeoutSuccess =
        !CpReserve(bi, state, CP_RING_DWORDS);
    if (!result->NearFullSuccess || !result->ReserveTimeoutSuccess)
        goto fail;

    remaining = CP_RING_DWORDS - state->WritePointer;
    while (remaining > CP_DEBUG_MAX_DWORDS) {
        if (!RadeonCpDebugSubmitNoops(
                bi, CP_DEBUG_MAX_DWORDS, TRUE))
            return FALSE;
        remaining = CP_RING_DWORDS - state->WritePointer;
    }
    result->WrapBefore = state->WritePointer;
    crossingCount = remaining == CP_DEBUG_MAX_DWORDS
                        ? CP_DEBUG_MAX_DWORDS
                        : remaining + CP_RING_ALIGNMENT;
    if (!RadeonCpDebugSubmitNoops(bi, crossingCount, TRUE))
        return FALSE;
    result->WrapAfter = state->WritePointer;
    result->WrapSuccess = result->WrapAfter < result->WrapBefore;
    if (!result->WrapSuccess)
        goto fail;
    return TRUE;

fail:
    RadeonCpAbort(bi);
    return FALSE;
}

#endif

static BOOL CpConfigureRing(struct BoardInfo *bi,
                            struct RadeonCpState *state)
{
    ULONG startup[2];

    if (!RadeonWrite32(bi, RADEON_CP_RB_WPTR_DELAY, 0x40UL) ||
        !RadeonWrite32(bi, RADEON_CP_RB_CNTL, CP_RB_CNTL_VALUE) ||
        !RadeonWrite32(bi, RADEON_CP_RB_BASE,
                       state->RingGpuAddress) ||
        !RadeonWrite32(bi, RADEON_CP_RB_RPTR_ADDR, 0) ||
        !RadeonWrite32(bi, RADEON_SCRATCH_ADDR, 0) ||
        !RadeonWrite32(bi, RADEON_SCRATCH_UMSK, 0) ||
        !RadeonWrite32(bi, RADEON_CP_RB_CNTL,
                       CP_RB_CNTL_VALUE | RADEON_RB_RPTR_WR_ENA) ||
        !RadeonWrite32(bi, RADEON_CP_RB_RPTR_WR, 0) ||
        !RadeonWrite32(bi, RADEON_CP_RB_WPTR, 0) ||
        !RadeonWrite32(bi, RADEON_CP_RB_CNTL, CP_RB_CNTL_VALUE))
        return FALSE;
    RadeonDelayUs(10);
    state->WritePointer = 0;

    if (!RadeonWrite32(bi, RADEON_CP_CSQ_MODE, 0x00001050UL) ||
        !RadeonWrite32(bi, RADEON_CP_RB_WPTR_DELAY, 0) ||
        !RadeonWrite32(bi, RADEON_CP_CSQ_MODE,
                       CP_CSQ_CACHE_PARTITION) ||
        !RadeonWrite32(bi, RADEON_CP_CSQ_CNTL,
                       RADEON_CSQ_PRIBM_INDBM))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_CP_CSQ_CNTL);

    state->Ready = TRUE;
    startup[0] = RADEON_CP_PACKET0(RADEON_ISYNC_CNTL, 0);
    startup[1] = RADEON_ISYNC_ANY2D_IDLE3D |
                 RADEON_ISYNC_ANY3D_IDLE2D |
                 RADEON_ISYNC_WAIT_IDLEGUI |
                 RADEON_ISYNC_CPSCRATCH_IDLEGUI;
    return CpCommit(bi, state, startup, 2);
}

static BOOL CpRingTest(struct BoardInfo *bi,
                       struct RadeonCpState *state)
{
    ULONG test[2];
    ULONG count;

    if (!RadeonWrite32(bi, RADEON_SCRATCH_REG0, CP_TEST_BEFORE))
        return FALSE;
    test[0] = RADEON_CP_PACKET0(RADEON_SCRATCH_REG0, 0);
    test[1] = CP_TEST_AFTER;
    if (!CpCommit(bi, state, test, 2))
        return FALSE;

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if (RadeonRead32(bi, RADEON_SCRATCH_REG0) == CP_TEST_AFTER)
            return TRUE;
        RadeonDelayUs(1);
    }
    return FALSE;
}

static BOOL CpWaitCommandStreamIdle(struct BoardInfo *bi)
{
    ULONG count;

    for (count = 0; count < CP_TIMEOUT_POLLS; ++count) {
        if (!(RadeonRead32(bi, RADEON_RBBM_STATUS) &
              RADEON_CP_CMDSTRM_BUSY))
            return TRUE;
        RadeonDelayUs(1);
    }
    return FALSE;
}

static BOOL CpInvalidateHostReadBuffer(struct BoardInfo *bi)
{
    ULONG host = RadeonRead32(bi, RADEON_HOST_PATH_CNTL);

    if (!RadeonWrite32(bi, RADEON_HOST_PATH_CNTL,
                       host | RADEON_HDP_READ_BUFFER_INVALIDATE))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_HOST_PATH_CNTL);
    if (!RadeonWrite32(bi, RADEON_HOST_PATH_CNTL, host))
        return FALSE;
    (void)RadeonRead32(bi, RADEON_HOST_PATH_CNTL);
    return TRUE;
}

static void CpDisable(struct BoardInfo *bi,
                      struct RadeonCpState *state, BOOL orderly)
{
    BOOL idle = TRUE;

    if (!state)
        return;
    if (orderly && state->Ready && state->PendingFence &&
        !RadeonCpWait(bi))
        idle = FALSE;
    state->Ready = FALSE;
    state->PendingFence = 0;
    (void)RadeonWrite32(bi, RADEON_CP_CSQ_MODE, 0);
    (void)RadeonWrite32(bi, RADEON_CP_CSQ_CNTL, 0);
    (void)RadeonRead32(bi, RADEON_CP_CSQ_CNTL);
    if (!CpWaitCommandStreamIdle(bi))
        idle = FALSE;
    if (!idle)
        (void)CpReset(bi);
}

static void CpRestoreBus(struct BoardInfo *bi,
                          struct RadeonCpState *state)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    if (!data || !state || !state->BusConfigured)
        return;
    (void)RadeonWrite32(bi, RADEON_BUS_CNTL, state->SavedBusCntl);
    PromWriteConfigWord(data->Device, state->SavedCommand,
                        PROM_PCI_COMMAND);
    state->BusConfigured = FALSE;
}

BOOL RadeonCpInitialize(struct BoardInfo *bi)
{
    struct ExecBase *SysBase = bi ? bi->ExecBase : NULL;
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG memoryBase;
    ULONG ringAddress;
    ULONG ringOffset;

    if (!SysBase || !data || data->CpState || !data->Device ||
        !bi->MemoryBase || !bi->MemoryIOBase)
        return FALSE;

    state = AllocMem(sizeof(*state), MEMF_PUBLIC | MEMF_CLEAR);
    if (!state)
        return FALSE;
    data->CpState = state;
    if (!CpOpenTimer(SysBase, state))
        goto fail;
#ifdef DEBUG
    state->DebugStaging = AllocMem(
        CP_DEBUG_MAX_DWORDS * sizeof(ULONG), MEMF_PUBLIC);
#endif
    state->RingMemory = RadeonAllocatePrivateVram(bi, CP_RING_SIZE);
    if (!state->RingMemory)
        goto fail;

    memoryBase = (ULONG)bi->MemoryBase;
    ringAddress = (ULONG)state->RingMemory;
    if (ringAddress < memoryBase)
        goto fail;
    ringOffset = ringAddress - memoryBase;
    if (ringOffset > data->InstalledVram ||
        CP_RING_SIZE > data->InstalledVram - ringOffset ||
        ringOffset > bi->MemorySpaceSize ||
        CP_RING_SIZE > bi->MemorySpaceSize - ringOffset ||
        data->FramebufferGpuBase > ~0UL - ringOffset)
        goto fail;
    state->RingGpuAddress = data->FramebufferGpuBase + ringOffset;
    if (state->RingGpuAddress & 4095UL)
        goto fail;

    state->SavedCommand = PromReadConfigWord(data->Device,
                                              PROM_PCI_COMMAND);
    state->SavedBusCntl = RadeonRead32(bi, RADEON_BUS_CNTL);
    state->BusConfigured = TRUE;
    PromWriteConfigWord(data->Device,
                        state->SavedCommand | PROM_PCI_COMMAND_MASTER,
                        PROM_PCI_COMMAND);
    if (!(PromReadConfigWord(data->Device, PROM_PCI_COMMAND) &
          PROM_PCI_COMMAND_MASTER) ||
        !RadeonWrite32(bi, RADEON_BUS_CNTL,
                       state->SavedBusCntl & ~RADEON_BUS_MASTER_DIS) ||
        !CpReset(bi) || !CpLoadMicrocode(bi) ||
        !CpConfigureRing(bi, state) || !CpRingTest(bi, state))
        goto fail;

    state->NextFence = 1;
    RLOG("Radeon9200: R200 CP ready ring=%lx gpu=%lx rptr=%lx "
         "wptr=%lx\n",
         (ULONG)state->RingMemory, state->RingGpuAddress,
         RadeonRead32(bi, RADEON_CP_RB_RPTR),
         RadeonRead32(bi, RADEON_CP_RB_WPTR));
    return TRUE;

fail:
    RLOG("Radeon9200: R200 CP unavailable; retaining direct MMIO\n");
    RadeonCpShutdown(bi);
    return FALSE;
}

BOOL RadeonCpRecover(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;

    if (!data || !data->CpState || !data->Device)
        return FALSE;
    state = data->CpState;
    if (state->Ready)
        return TRUE;

    state->SavedCommand = PromReadConfigWord(data->Device,
                                              PROM_PCI_COMMAND);
    state->SavedBusCntl = RadeonRead32(bi, RADEON_BUS_CNTL);
    state->BusConfigured = TRUE;
    PromWriteConfigWord(data->Device,
                        state->SavedCommand | PROM_PCI_COMMAND_MASTER,
                        PROM_PCI_COMMAND);
    if (!(PromReadConfigWord(data->Device, PROM_PCI_COMMAND) &
          PROM_PCI_COMMAND_MASTER) ||
        !RadeonWrite32(bi, RADEON_BUS_CNTL,
                       state->SavedBusCntl & ~RADEON_BUS_MASTER_DIS) ||
        !CpReset(bi) || !CpLoadMicrocode(bi) ||
        !CpConfigureRing(bi, state) || !CpRingTest(bi, state)) {
        CpDisable(bi, state, FALSE);
        CpRestoreBus(bi, state);
        RLOG("Radeon9200: R200 CP recovery failed; retaining direct MMIO\n");
        return FALSE;
    }

    state->PendingFence = 0;
    state->PendingUnfenced = 0;
    state->NextFence = 1;
    RLOG("Radeon9200: R200 CP recovered ring=%lx gpu=%lx\n",
         (ULONG)state->RingMemory, state->RingGpuAddress);
    return TRUE;
}

void RadeonCpAbort(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    if (!data || !data->CpState)
        return;
    Radeon3DInvalidateService(bi);
    CpDisable(bi, data->CpState, FALSE);
    CpRestoreBus(bi, data->CpState);
}

void RadeonCpShutdown(struct BoardInfo *bi)
{
    struct ExecBase *SysBase = bi ? bi->ExecBase : NULL;
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;

    if (!SysBase || !data || !data->CpState)
        return;
    state = data->CpState;
    CpDisable(bi, state, TRUE);
    CpRestoreBus(bi, state);
    if (state->RingMemory)
        (void)RadeonFreePrivateVram(bi, state->RingMemory,
                                    CP_RING_SIZE);
    if (state->TimerOpen) {
        CloseDevice((struct IORequest *)&state->TimerRequest);
        state->TimerOpen = FALSE;
    }
#ifdef DEBUG
    if (state->DebugStaging)
        FreeMem(state->DebugStaging,
                CP_DEBUG_MAX_DWORDS * sizeof(ULONG));
#endif
    data->CpState = NULL;
    FreeMem(state, sizeof(*state));
}

BOOL RadeonCpIsReady(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    return data && data->CpState && data->CpState->Ready;
}

BOOL RadeonCpSubmit(struct BoardInfo *bi, const ULONG *commands,
                    ULONG commandCount)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG batch[CP_MAX_COMMAND_DWORDS];
    ULONG sequence;
    ULONG index;

    if (!data || !data->CpState || !data->CpState->Ready ||
        !commands || !commandCount ||
        commandCount > CP_MAX_COMMAND_DWORDS - CP_FENCE_DWORDS)
        return FALSE;
    state = data->CpState;
    for (index = 0; index < commandCount; ++index)
        batch[index] = commands[index];

    sequence = state->NextFence++;
    if (!sequence)
        sequence = state->NextFence++;
    batch[index++] = RADEON_CP_PACKET0(RADEON_DSTCACHE_CTLSTAT, 0);
    batch[index++] = CP_CACHE_FLUSH_ALL;
    batch[index++] = RADEON_CP_PACKET0(RADEON_WAIT_UNTIL, 0);
    batch[index++] = RADEON_WAIT_2D_IDLECLEAN |
                     RADEON_WAIT_HOST_IDLECLEAN |
                     RADEON_WAIT_DMA_GUI_IDLE;
    batch[index++] = RADEON_CP_PACKET0(RADEON_SCRATCH_REG0, 0);
    batch[index++] = sequence;

    if (!CpCommit(bi, state, batch, index))
        return FALSE;
    state->PendingFence = sequence;
    return TRUE;
}

BOOL RadeonCpSubmitStream(struct BoardInfo *bi, const ULONG *commands,
                          ULONG commandCount, BOOL addFence,
                          ULONG *fenceOut)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG sequence = 0;

    if (fenceOut)
        *fenceOut = 0;
    if (!data || !data->CpState || !data->CpState->Ready ||
        !commands || !commandCount ||
        commandCount > RADEON3D_MAX_BATCH_DWORDS)
        return FALSE;
    state = data->CpState;
    if (addFence) {
        sequence = state->NextFence++;
        if (!sequence)
            sequence = state->NextFence++;
    }
    if (!CpCommitStream(bi, state, commands, commandCount,
                        addFence, sequence))
        return FALSE;
    if (addFence) {
        state->PendingFence = sequence;
        /* A fenced submission covers every earlier one, fence-less included. */
        state->PendingUnfenced = 0;
        if (fenceOut)
            *fenceOut = sequence;
    } else if (state->PendingUnfenced != ~0UL) {
        ++state->PendingUnfenced;
    }
    return TRUE;
}

static BOOL CpFenceReached(ULONG current, ULONG fence)
{
    return fence && (LONG)(current - fence) >= 0;
}

BOOL RadeonCpTestFence(struct BoardInfo *bi, ULONG fence)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG current;

    if (!data || !data->CpState || !data->CpState->Ready || !fence)
        return FALSE;
    state = data->CpState;
    current = RadeonRead32(bi, RADEON_SCRATCH_REG0);
    if (!CpFenceReached(current, fence))
        return FALSE;
    if (!CpInvalidateHostReadBuffer(bi))
        return FALSE;
    if (state->PendingFence &&
        CpFenceReached(current, state->PendingFence))
        state->PendingFence = 0;
    return TRUE;
}

BOOL RadeonCpWaitFence(struct BoardInfo *bi, ULONG fence,
                       ULONG timeoutMs)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG timeoutTicks;
    ULONG deadline;

    if (!data || !data->CpState || !fence)
        return FALSE;
    state = data->CpState;
    if (!timeoutMs)
        return RadeonCpTestFence(bi, fence);
    if (!state->TimerOpen || !state->EClockRate)
        return FALSE;
    if (timeoutMs > CP_MAX_FENCE_WAIT_MS)
        timeoutMs = CP_MAX_FENCE_WAIT_MS;
    timeoutTicks = CpWaitTicks(state, timeoutMs);
    deadline = CpClock(state) + timeoutTicks;
    for (;;) {
        if (RadeonCpTestFence(bi, fence))
            return TRUE;
        if ((LONG)(CpClock(state) - deadline) >= 0)
            return FALSE;
        RadeonDelayUs(1);
    }
}

BOOL RadeonCpWait(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;
    ULONG lastReadPointer;
    ULONG deadline = 0;
    ULONG stall = 0;
    ULONG polls = 0;
    ULONG scratch;

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    state = data->CpState;
    if (!state->PendingFence)
        return TRUE;

    /* The pending fence retires after every earlier submission was
     * consumed, so RB_RPTR advancing proves progress even while the
     * scratch write itself is still far ahead. The fence is tested on
     * every poll exactly as before; progress and the EClock deadline are
     * sampled every CP_PROGRESS_EVERY-th poll so the contended loop stays
     * as cheap as the original single-read poll. */
    if (state->TimerOpen && state->EClockRate)
        deadline = CpClock(state) + CpWaitTicks(state, CP_RING_WAIT_MS);
    lastReadPointer = RadeonRead32(bi, RADEON_CP_RB_RPTR) & CP_RING_MASK;
    for (;;) {
        scratch = RadeonRead32(bi, RADEON_SCRATCH_REG0);
        if (scratch == state->PendingFence) {
            if (!CpInvalidateHostReadBuffer(bi))
                return FALSE;
            state->PendingFence = 0;
            /* The fence retires only after every earlier submission was
             * consumed, fence-less ones included. */
            state->PendingUnfenced = 0;
            return TRUE;
        }
        if (++polls >= CP_PROGRESS_EVERY) {
            ULONG readPointer = RadeonRead32(bi, RADEON_CP_RB_RPTR) &
                                CP_RING_MASK;
            polls = 0;
            if (readPointer != lastReadPointer)
                lastReadPointer = readPointer;
            else if (++stall >= CP_STALL_POLLS / CP_PROGRESS_EVERY)
                return FALSE;
            if (deadline && (LONG)(CpClock(state) - deadline) >= 0)
                return FALSE;
        }
        RadeonDelayUs(1);
    }
}

/* Wait until the CP has consumed the whole ring (RB_RPTR catches WPTR),
 * covering fence-less submissions that PendingFence cannot name. The 2D
 * engine transition needs this before it rewrites the shared baseline
 * (HOST_PATH_CNTL/RB3D_CNTL/DP_DATATYPE): the per-dispatch fence used to
 * make that rewrite safe, and coalescing removed it. A drained ring costs
 * one register read. */
/* Wait until the CP and engines are truly idle, covering fence-less
 * submissions that PendingFence cannot name. RB_RPTR is NOT sufficient: for
 * an indirect dispatch the CP advances the read pointer as soon as it reads
 * the 3-dword ring entry, while the IB fetch/execution is still in progress
 * (the 2026-09-20 console-rise corruption). CpWaitGuiIdle() gives the same
 * full-idle guarantee the old per-dispatch WAIT_UNTIL provided, and is only
 * paid at MMIO-poking transitions (2D baseline restore), not per dispatch. */
BOOL RadeonCpWaitDrained(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    state = data->CpState;
    if (!state->PendingUnfenced)
        return TRUE;
    if (!CpWaitGuiIdle(bi))
        return FALSE;
    state->PendingUnfenced = 0;
    return TRUE;
}

/* Lease support: bounded full-idle wait exported for lease teardown on a
 * session close while a lease is still live. */
BOOL RadeonCpWaitIdle(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    return CpWaitGuiIdle(bi);
}

/* TRUE while fence-less submissions are in flight. MMIO writes to the
 * engine baseline (CSQ_MODE/DP_DATATYPE guard, 2D RestoreEngineState) must
 * not happen then; the fetch the CP may be performing depends on them. */
BOOL RadeonCpUnfencedPending(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    return data->CpState->PendingUnfenced != 0;
}

/* Interface-20 lease support. The lease holder reads the ring through the
 * 1:1 alias and kicks WPTR over MMIO, so the service needs the ring
 * parameters and the fence sequence to hand out, plus a way to re-arm the
 * 68k state afterwards. */
BOOL RadeonCpGetRingInfo(struct BoardInfo *bi, APTR *cpuAddressOut,
                         ULONG *gpuAddressOut, ULONG *dwordsOut,
                         ULONG *maskOut)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;

    if (!data || !data->CpState || !data->CpState->Ready)
        return FALSE;
    state = data->CpState;
    if (cpuAddressOut)
        *cpuAddressOut = state->RingMemory;
    if (gpuAddressOut)
        *gpuAddressOut = state->RingGpuAddress;
    if (dwordsOut)
        *dwordsOut = CP_RING_DWORDS;
    if (maskOut)
        *maskOut = CP_RING_MASK;
    return TRUE;
}

ULONG RadeonCpCurrentFence(struct BoardInfo *bi)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);

    if (!data || !data->CpState || !data->CpState->Ready)
        return 0;
    return data->CpState->NextFence;
}

/* Re-arm after a lease: the PPC advanced WPTR itself. Called with
 * BoardLock held. lastFence == 0 means the lease holder submitted
 * nothing; the sequence and write pointer stay untouched apart from
 * clearing pending state. */
void RadeonCpAdoptFence(struct BoardInfo *bi, ULONG lastFence)
{
    struct RadeonBoardData *data = RadeonGetBoardData(bi);
    struct RadeonCpState *state;

    if (!data || !data->CpState)
        return;
    state = data->CpState;
    state->PendingFence = 0;
    state->PendingUnfenced = 0;
    if (lastFence) {
        state->NextFence = lastFence + 1UL;
        if (!state->NextFence)
            ++state->NextFence;
        state->WritePointer = RadeonRead32(bi, RADEON_CP_RB_RPTR) &
                              CP_RING_MASK;
    }
}
