#ifndef BLITZDX_X64_MODULE_FORMAT_H
#define BLITZDX_X64_MODULE_FORMAT_H

#include <cstdint>

namespace blitzdx {
namespace linker {

static const std::uint8_t kX64ModuleMagic[8] = {
    'B', 'D', 'X', '6', '4', 'M', 'D', 'L'
};
static const std::uint32_t kX64ModuleVersion = 1;

enum class X64RelocationKind : std::uint32_t {
    Relative32 = 1,
    Absolute64 = 2
};

} // namespace linker
} // namespace blitzdx

#endif
