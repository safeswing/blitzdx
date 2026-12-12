#ifndef BLITZDX_X64_MODULE_FORMAT_H
#define BLITZDX_X64_MODULE_FORMAT_H

#include <cstdint>

namespace blitzdx {
namespace linker {

static const std::uint8_t kX64ModuleMagic[8] = {
    'B', 'D', 'X', '6', '4', 'M', 'D', 'L'
};
static const std::uint32_t kX64ModuleVersion = 2;

enum class X64RelocationKind : std::uint32_t {
    Relative32 = 1,
    Absolute64 = 2
};

struct X64FunctionUnwindRecord {
    std::uint32_t beginOffset;
    std::uint32_t endOffset;
    std::uint32_t frameBytes;
};

} // namespace linker
} // namespace blitzdx

#endif
