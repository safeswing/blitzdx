#ifndef BLITZDX_X64_UNWIND_H
#define BLITZDX_X64_UNWIND_H

#include "module_format.h"

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace blitzdx {
namespace linker {

static inline std::size_t x64AlignUp4(std::size_t value) {
    return (value + 3u) & ~static_cast<std::size_t>(3u);
}

static inline bool x64UnwindCodeSlots(std::uint32_t frameBytes, std::size_t *slots) {
    if (!slots || (frameBytes & 15u) != 0) return false;

    // Every generated function pushes RBP and establishes RBP = RSP.
    // A nonzero local frame is allocated by one SUB RSP, imm32 instruction.
    std::size_t count = 2; // UWOP_SET_FPREG and UWOP_PUSH_NONVOL.
    if (frameBytes != 0) {
        if (frameBytes <= 128u) count += 1;           // UWOP_ALLOC_SMALL.
        else if (frameBytes <= 0x7FFF8u) count += 2;  // UWOP_ALLOC_LARGE, OpInfo 0.
        else count += 3;                              // UWOP_ALLOC_LARGE, OpInfo 1.
    }
    if (count & 1u) ++count;
    *slots = count;
    return true;
}

static inline bool x64UnwindAllocationSize(std::size_t codeSize,
                                            std::size_t functionCount,
                                            std::size_t *allocationSize) {
    if (!allocationSize) return false;
    const std::size_t maximum = (std::numeric_limits<std::size_t>::max)();
    std::size_t offset = x64AlignUp4(codeSize);
    if (functionCount > (maximum - offset) / sizeof(RUNTIME_FUNCTION)) return false;
    offset += functionCount * sizeof(RUNTIME_FUNCTION);
    offset = x64AlignUp4(offset);
    // The largest supported UNWIND_INFO occupies 16 bytes.
    if (functionCount > (maximum - offset) / 16u) return false;
    offset += functionCount * 16u;
    if (offset > (std::numeric_limits<std::uint32_t>::max)()) return false;
    *allocationSize = offset;
    return true;
}

static inline void x64SetUnwindCode(PUNWIND_INFO info, std::size_t slot,
                                    UCHAR codeOffset, UCHAR operation, UCHAR operationInfo) {
    info->UnwindCode[slot].CodeOffset = codeOffset;
    info->UnwindCode[slot].UnwindOp = operation;
    info->UnwindCode[slot].OpInfo = operationInfo;
}

static inline bool x64BuildFunctionTable(
    void *allocationBase,
    std::uint32_t codeSize,
    const std::vector<X64FunctionUnwindRecord> &functions,
    PRUNTIME_FUNCTION *functionTable) {

    if (!allocationBase || !functionTable) return false;
    *functionTable = 0;
    if (functions.empty()) return true;

    std::size_t allocationSize = 0;
    if (!x64UnwindAllocationSize(codeSize, functions.size(), &allocationSize)) return false;

    const std::size_t tableOffset = x64AlignUp4(codeSize);
    const std::size_t tableBytes = functions.size() * sizeof(RUNTIME_FUNCTION);
    std::size_t unwindOffset = x64AlignUp4(tableOffset + tableBytes);
    if (unwindOffset > allocationSize) return false;

    PRUNTIME_FUNCTION table = reinterpret_cast<PRUNTIME_FUNCTION>(
        static_cast<std::uint8_t *>(allocationBase) + tableOffset);
    std::memset(table, 0, tableBytes);

    std::uint32_t previousEnd = 0;
    for (std::size_t i = 0; i < functions.size(); ++i) {
        const X64FunctionUnwindRecord &function = functions[i];
        if (function.beginOffset >= function.endOffset || function.endOffset > codeSize ||
            function.frameBytes > 0x7FFFFFFFu || (function.frameBytes & 15u) != 0 ||
            (i != 0 && function.beginOffset < previousEnd)) return false;

        std::size_t codeSlots = 0;
        if (!x64UnwindCodeSlots(function.frameBytes, &codeSlots)) return false;
        const std::size_t infoBytes = 4u + codeSlots * sizeof(UNWIND_CODE);
        if (unwindOffset > allocationSize || infoBytes > allocationSize - unwindOffset ||
            unwindOffset > (std::numeric_limits<std::uint32_t>::max)()) return false;

        PUNWIND_INFO info = reinterpret_cast<PUNWIND_INFO>(
            static_cast<std::uint8_t *>(allocationBase) + unwindOffset);
        std::memset(info, 0, infoBytes);
        info->Version = 1;
        info->Flags = 0;
        info->SizeOfProlog = function.frameBytes ? 11 : 4;
        info->FrameRegister = 5; // RBP.
        info->FrameOffset = 0;

        std::size_t slot = 0;
        if (function.frameBytes != 0) {
            if (function.frameBytes <= 128u) {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_SMALL,
                    static_cast<UCHAR>(function.frameBytes / 8u - 1u));
            } else if (function.frameBytes <= 0x7FFF8u) {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_LARGE, 0);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes / 8u);
            } else {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_LARGE, 1);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes & 0xFFFFu);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes >> 16);
            }
        }

        // The generated prologue is PUSH RBP (1 byte), MOV RBP,RSP (3 bytes),
        // then optional SUB RSP,imm32 (7 bytes). Codes are descending by offset.
        x64SetUnwindCode(info, slot++, 4, UWOP_SET_FPREG, 0);
        x64SetUnwindCode(info, slot++, 1, UWOP_PUSH_NONVOL, 5);
        info->CountOfCodes = static_cast<UCHAR>(slot);

        table[i].BeginAddress = function.beginOffset;
        table[i].EndAddress = function.endOffset;
        table[i].UnwindData = static_cast<DWORD>(unwindOffset);

        unwindOffset = x64AlignUp4(unwindOffset + infoBytes);
        previousEnd = function.endOffset;
    }

    *functionTable = table;
    return true;
}

} // namespace linker
} // namespace blitzdx

#endif