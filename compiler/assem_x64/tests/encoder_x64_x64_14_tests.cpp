#include "../encoder_x64.h"
#include <iostream>
#include <vector>

using namespace blitzdx::x64;

static bool expect(const char *name, const Encoder &encoder, const std::vector<unsigned char> &expected) {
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

    encoder.callRegister(Register::R10);
    ok = expect("CALL R10", encoder, std::vector<unsigned char>{0x41, 0xFF, 0xD2}) && ok;
    encoder.clear();

    encoder.jumpRegister(Register::R11);
    ok = expect("JMP R11", encoder, std::vector<unsigned char>{0x41, 0xFF, 0xE3}) && ok;
    encoder.clear();

    encoder.signExtendAccumulator(Width::W32);
    ok = expect("CDQ", encoder, std::vector<unsigned char>{0x99}) && ok;
    encoder.clear();

    encoder.signExtendAccumulator(Width::W64);
    ok = expect("CQO", encoder, std::vector<unsigned char>{0x48, 0x99}) && ok;
    encoder.clear();

    encoder.divideSigned(Register::RCX, Width::W32);
    ok = expect("IDIV ECX", encoder, std::vector<unsigned char>{0xF7, 0xF9}) && ok;
    encoder.clear();

    encoder.signExtend32(Register::RCX, Register::RAX);
    ok = expect("MOVSXD RCX,EAX", encoder, std::vector<unsigned char>{0x48, 0x63, 0xC8}) && ok;

    if (!ok) return 1;
    std::cout << "All X64.14 encoder extension tests passed.\n";
    return 0;
}
