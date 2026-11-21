/*
 * 3D hand-off API (include/evergreen3d.h, docs/03-3d-handoff.md): a 3D
 * client (MiniGL) takes the engine lock, runs its indirect buffers through
 * the same ring as the 2D hooks, waits on fences, gives the engine back.
 */
#include <proto/exec.h>

#include "chip.h"
#include "eg_layout.h"
#define EG3D_NO_INLINES
#include "evergreen3d.h"

static struct EgBoard *Board(struct EgChipBase *base)
{
    return base && base->BoardInfo ? EgGetBoard(base->BoardInfo) : NULL;
}

BOOL Eg3DGetInfo(__REGA0(struct Eg3DInfo *info), __REGA6(struct EgChipBase *base))
{
    struct EgBoard *board = Board(base);
    struct EgHw *hw;
    ULONG gpuOnly;

    if (!board || !info || !board->AccelReady)
        return FALSE;
    hw = &board->Hw;
    gpuOnly = EG_GPU_TEMP(hw->ApertureSize) + EG_GPU_TEMP_SIZE;
    info->Version = EG3D_VERSION;
    info->StructSize = sizeof(*info);
    info->Aperture = (APTR)hw->Vram;
    info->ApertureSize = hw->ApertureLimit;
    info->VramSize = hw->VramSize;
    info->VramGpuBase = hw->VramGpuBase;
    info->ScratchOffset = board->PrivOffset + EG_PRIV_UPLOAD;
    info->ScratchSize = EG_UPLOAD_SIZE;
    info->ReserveOffset = board->Reserve3DOffset;
    info->ReserveSize = board->Reserve3DSize;
    info->GpuOnlyOffset = gpuOnly;
    info->GpuOnlySize = hw->VramSize > gpuOnly ? hw->VramSize - gpuOnly : 0;
    info->Registers = (APTR)hw->Mmio;
    info->RegistersSize = hw->MmioSize;
    info->DeviceId = hw->DeviceId;
    info->Pad = 0;
    return TRUE;
}

BOOL Eg3DLock(__REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base->ExecBase;
    struct EgBoard *board = Board(base);

    if (!board || !board->AccelReady)
        return FALSE;
    ObtainSemaphore(&board->EngineLock);
    board->Locked3D = 1;
    return TRUE;
}

void Eg3DUnlock(__REGA6(struct EgChipBase *base))
{
    struct ExecBase *SysBase = base->ExecBase;
    struct EgBoard *board = Board(base);

    if (!board || !board->Locked3D)
        return;
    eg_draw_invalidate(&board->Draw);
    board->Locked3D = 0;
    ReleaseSemaphore(&board->EngineLock);
}

ULONG Eg3DSubmit(__REGD0(ULONG offset), __REGD1(ULONG dwords),
                 __REGA6(struct EgChipBase *base))
{
    struct EgBoard *board = Board(base);

    if (!board || !board->Locked3D || !dwords || (offset & 3) ||
        offset + dwords * 4 > board->Hw.ApertureLimit || board->Cp.Dead)
        return 0;
    if (!eg_cp_ib(&board->Cp, offset, dwords))
        return 0;
    board->AccelPending = 1;
    return eg_cp_fence(&board->Cp);
}

BOOL Eg3DWait(__REGD0(ULONG fence), __REGA6(struct EgChipBase *base))
{
    struct EgBoard *board = Board(base);
    return board && eg_cp_wait(&board->Cp, fence);
}

BOOL Eg3DDone(__REGD0(ULONG fence), __REGA6(struct EgChipBase *base))
{
    struct EgBoard *board = Board(base);
    return board && eg_cp_fence_done(&board->Cp, fence);
}
