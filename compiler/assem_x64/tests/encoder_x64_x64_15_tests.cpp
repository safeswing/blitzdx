#include "../encoder_x64.h"
#include <iostream>
#include <vector>

using namespace blitzdx::x64;

static bool expect(const char *name, const Encoder &encoder,
                   const std::vector<unsigned char> &expected) {
    if (encoder.bytes() != expected) {
        std::cerr << "[FAIL] " << name << " byte sequence mismatch\n";
        return false;
    }
    std::cout << "[PASS] " << name << "\n";
    return true;
}

int main() {
    bool ok = true;
    Encoder encoder;

    encoder.callSymbol("_fprint");
    ok = expect("absolute64 CALL symbol through R11", encoder,
        std::vector<unsigned char>{0x49, 0xBB, 0, 0, 0, 0, 0, 0, 0, 0,
                                   0x41, 0xFF, 0xD3}) && ok;
    if (encoder.relocations().size() != 1 ||
        encoder.relocations()[0].kind != RelocationKind::Absolute64 ||
        encoder.relocations()[0].offset != 2 ||
        encoder.relocations()[0].symbol != "_fprint") {
        std::cerr << "[FAIL] CALL symbol relocation metadata mismatch\n";
        ok = false;
    } else {
        std::cout << "[PASS] CALL symbol has an ABS64 relocation\n";
    }

    encoder.clear();
    encoder.emitAbsoluteSymbol("_array_descriptor");
    ok = expect(".dq symbol placeholder", encoder,
        std::vector<unsigned char>{0, 0, 0, 0, 0, 0, 0, 0}) && ok;
    if (encoder.relocations().size() != 1 ||
        encoder.relocations()[0].kind != RelocationKind::Absolute64 ||
        encoder.relocations()[0].offset != 0) {
        std::cerr << "[FAIL] .dq symbol relocation metadata mismatch\n";
        ok = false;
    } else {
        std::cout << "[PASS] .dq symbol has an ABS64 relocation\n";
    }

    if (!ok) return 1;
    std::cout << "All X64.15 encoder tests passed.\n";
    return 0;
}
