#include "../encoder_x64.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using blitzdx::x64::BinaryOp;
using blitzdx::x64::Condition;
using blitzdx::x64::Encoder;
using blitzdx::x64::MemoryOperand;
using blitzdx::x64::Register;
using blitzdx::x64::Width;

static bool expectBytes(const char *name, const Encoder &encoder,
                        const std::vector<std::uint8_t> &expected) {
    const std::vector<std::uint8_t> &actual = encoder.bytes();
    if (actual == expected) {
        std::cout << "[PASS] " << name << '\n';
        return true;
    }

    std::cerr << "[FAIL] " << name << "\n  expected:";
    for (std::size_t i = 0; i < expected.size(); ++i)
        std::cerr << " " << std::hex << static_cast<unsigned>(expected[i]);
    std::cerr << "\n  actual:  ";
    for (std::size_t i = 0; i < actual.size(); ++i)
        std::cerr << " " << std::hex << static_cast<unsigned>(actual[i]);
    std::cerr << std::dec << '\n';
    return false;
}

static bool testMovImmediate64() {
    Encoder encoder;
    encoder.movImmediate(Register::RAX, 0x1122334455667788ULL, Width::W64);
    return expectBytes("MOV rax, imm64", encoder,
        { 0x48, 0xB8, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11 });
}

static bool testExtendedRegisterMove() {
    Encoder encoder;
    encoder.movRegister(Register::R9, Register::R12, Width::W64);
    return expectBytes("REX.R + REX.B register move", encoder,
        { 0x4D, 0x89, 0xE1 });
}

static bool testR13ZeroDisplacement() {
    Encoder encoder;
    encoder.movLoad(Register::RAX, MemoryOperand::Base(Register::R13), Width::W64);
    return expectBytes("[r13] uses a zero disp8", encoder,
        { 0x49, 0x8B, 0x45, 0x00 });
}

static bool testRspSib() {
    Encoder encoder;
    encoder.movStore(MemoryOperand::Base(Register::RSP, 8), Register::RAX, Width::W64);
    return expectBytes("[rsp+8] emits SIB", encoder,
        { 0x48, 0x89, 0x44, 0x24, 0x08 });
}

static bool testExtendedIndexedSib() {
    Encoder encoder;
    encoder.movLoad(Register::RAX,
        MemoryOperand::BaseIndex(Register::R12, Register::R9, 4, 0x20), Width::W64);
    return expectBytes("extended base/index SIB addressing", encoder,
        { 0x4B, 0x8B, 0x44, 0x8C, 0x20 });
}

static bool testRipRelativeRelocation() {
    Encoder encoder;
    encoder.movLoad(Register::RAX, MemoryOperand::RipRelative("global_value"), Width::W64);
    if (!expectBytes("RIP-relative load placeholder", encoder,
        { 0x48, 0x8B, 0x05, 0xFC, 0xFF, 0xFF, 0xFF })) return false;
    if (encoder.relocations().size() != 1 ||
        encoder.relocations()[0].offset != 3 ||
        encoder.relocations()[0].symbol != "global_value" ||
        encoder.relocations()[0].addend != -4) {
        std::cerr << "[FAIL] RIP-relative relocation metadata\n";
        return false;
    }
    std::cout << "[PASS] RIP-relative relocation metadata\n";
    return true;
}

static bool testStackRegisters() {
    Encoder encoder;
    encoder.push(Register::R12);
    encoder.pop(Register::R15);
    return expectBytes("extended PUSH/POP registers", encoder,
        { 0x41, 0x54, 0x41, 0x5F });
}

static bool testExtendedDwordImmediate() {
    Encoder encoder;
    encoder.movImmediate(Register::R8, 0x12345678ULL, Width::W32);
    return expectBytes("MOV r8d, imm32", encoder,
        { 0x41, 0xB8, 0x78, 0x56, 0x34, 0x12 });
}

static bool testArithmetic() {
    Encoder encoder;
    encoder.binary(BinaryOp::Add, Register::R9, Register::R10, Width::W64);
    encoder.binaryImmediate(BinaryOp::Compare, Register::RCX, 7, Width::W64);
    return expectBytes("extended ADD and 64-bit CMP immediate", encoder,
        { 0x4D, 0x01, 0xD1, 0x48, 0x81, 0xF9, 0x07, 0x00, 0x00, 0x00 });
}

static bool testSymbolBranch() {
    Encoder encoder;
    encoder.jumpSymbol("loop_start");
    if (!expectBytes("symbolic JMP rel32 placeholder", encoder,
        { 0xE9, 0xFC, 0xFF, 0xFF, 0xFF })) return false;
    if (encoder.relocations().size() != 1 || encoder.relocations()[0].offset != 1 ||
        encoder.relocations()[0].symbol != "loop_start" || encoder.relocations()[0].addend != -4) {
        std::cerr << "[FAIL] symbolic JMP relocation metadata\n";
        return false;
    }
    std::cout << "[PASS] symbolic JMP relocation metadata\n";
    return true;
}

static bool testConditionalBranch() {
    Encoder encoder;
    encoder.conditionRelative(Condition::Equal, 0x12345678);
    return expectBytes("JZ rel32", encoder,
        { 0x0F, 0x84, 0x78, 0x56, 0x34, 0x12 });
}

int main() {
    bool passed = true;
    passed = testMovImmediate64() && passed;
    passed = testExtendedRegisterMove() && passed;
    passed = testR13ZeroDisplacement() && passed;
    passed = testRspSib() && passed;
    passed = testExtendedIndexedSib() && passed;
    passed = testRipRelativeRelocation() && passed;
    passed = testStackRegisters() && passed;
    passed = testExtendedDwordImmediate() && passed;
    passed = testArithmetic() && passed;
    passed = testSymbolBranch() && passed;
    passed = testConditionalBranch() && passed;
    if (!passed) return EXIT_FAILURE;
    std::cout << "All X64.13 encoder tests passed.\n";
    return EXIT_SUCCESS;
}
