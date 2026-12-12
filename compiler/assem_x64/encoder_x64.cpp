#include "encoder_x64.h"

#include <stdexcept>

namespace blitzdx {
namespace x64 {

namespace {

static unsigned regCode(Register reg) {
    return static_cast<unsigned>(reg);
}

static bool fitsInt8(std::int32_t value) {
    return value >= -128 && value <= 127;
}

static unsigned scaleBits(unsigned scale) {
    switch (scale) {
    case 1: return 0;
    case 2: return 1;
    case 4: return 2;
    case 8: return 3;
    default: throw std::invalid_argument("x64 SIB scale must be 1, 2, 4, or 8");
    }
}

static std::uint8_t groupFor(BinaryOp operation) {
    switch (operation) {
    case BinaryOp::Add: return 0;
    case BinaryOp::Or: return 1;
    case BinaryOp::And: return 4;
    case BinaryOp::Sub: return 5;
    case BinaryOp::Xor: return 6;
    case BinaryOp::Compare: return 7;
    default: throw std::invalid_argument("operation has no x64 group-1 immediate encoding");
    }
}

static std::uint8_t conditionCode(Condition condition) {
    return static_cast<std::uint8_t>(condition);
}

} // namespace

MemoryOperand::MemoryOperand()
    : hasBase(false), base(Register::RAX), hasIndex(false), index(Register::RAX),
      scale(1), ripRelative(false), displacement(0), symbol() {
}

MemoryOperand MemoryOperand::Base(Register baseRegister, std::int32_t disp) {
    MemoryOperand value;
    value.hasBase = true;
    value.base = baseRegister;
    value.displacement = disp;
    return value;
}

MemoryOperand MemoryOperand::BaseIndex(Register baseRegister, Register indexRegister,
                                       unsigned indexScale, std::int32_t disp) {
    MemoryOperand value;
    value.hasBase = true;
    value.base = baseRegister;
    value.hasIndex = true;
    value.index = indexRegister;
    value.scale = indexScale;
    value.displacement = disp;
    return value;
}

MemoryOperand MemoryOperand::Index(Register indexRegister, unsigned indexScale,
                                   std::int32_t disp) {
    MemoryOperand value;
    value.hasIndex = true;
    value.index = indexRegister;
    value.scale = indexScale;
    value.displacement = disp;
    return value;
}

MemoryOperand MemoryOperand::RipRelative(const std::string &name, std::int32_t addend) {
    MemoryOperand value;
    value.ripRelative = true;
    value.symbol = name;
    value.displacement = addend;
    return value;
}

MemoryOperand MemoryOperand::RipDisplacement(std::int32_t disp) {
    MemoryOperand value;
    value.ripRelative = true;
    value.displacement = disp;
    return value;
}

const std::vector<std::uint8_t> &Encoder::bytes() const {
    return code_;
}

const std::vector<Relocation> &Encoder::relocations() const {
    return relocations_;
}

void Encoder::clear() {
    code_.clear();
    relocations_.clear();
}

void Encoder::emitByte(std::uint8_t value) {
    code_.push_back(value);
}

void Encoder::emitWord(std::uint16_t value) {
    emitByte(static_cast<std::uint8_t>(value));
    emitByte(static_cast<std::uint8_t>(value >> 8));
}

void Encoder::emitDword(std::uint32_t value) {
    emitWord(static_cast<std::uint16_t>(value));
    emitWord(static_cast<std::uint16_t>(value >> 16));
}

void Encoder::emitQword(std::uint64_t value) {
    emitDword(static_cast<std::uint32_t>(value));
    emitDword(static_cast<std::uint32_t>(value >> 32));
}

void Encoder::emitRelativeSymbol(const std::string &symbol, std::int32_t addend) {
    if (symbol.empty()) throw std::invalid_argument("relative relocation requires a symbol");
    Relocation relocation;
    relocation.kind = RelocationKind::Relative32;
    relocation.offset = code_.size();
    relocation.symbol = symbol;
    relocation.addend = addend;
    relocations_.push_back(relocation);
    emitDword(static_cast<std::uint32_t>(addend));
}

void Encoder::emitAbsoluteSymbol(const std::string &symbol, std::int64_t addend) {
    if (symbol.empty()) throw std::invalid_argument("absolute relocation requires a symbol");
    Relocation relocation;
    relocation.kind = RelocationKind::Absolute64;
    relocation.offset = code_.size();
    relocation.symbol = symbol;
    relocation.addend = addend;
    relocations_.push_back(relocation);
    emitQword(0);
}

void Encoder::emitRex(bool w, bool r, bool x, bool b, bool force) {
    const std::uint8_t rex = static_cast<std::uint8_t>(
        0x40 | (w ? 0x08 : 0) | (r ? 0x04 : 0) |
        (x ? 0x02 : 0) | (b ? 0x01 : 0));
    if (force || rex != 0x40) emitByte(rex);
}

void Encoder::emitModRM(std::uint8_t mod, std::uint8_t reg, std::uint8_t rm) {
    emitByte(static_cast<std::uint8_t>((mod << 6) | ((reg & 7) << 3) | (rm & 7)));
}

void Encoder::emitDisplacement8(std::int32_t value) {
    emitByte(static_cast<std::uint8_t>(value));
}

void Encoder::emitDisplacement32(std::int32_t value) {
    emitDword(static_cast<std::uint32_t>(value));
}

void Encoder::emitRegisterModRM(std::uint8_t regField, Register rm, Width width,
                                std::uint8_t opcode1, std::uint8_t opcode2,
                                bool twoByteOpcode, bool rexW) {
    const unsigned rmCode = regCode(rm);
    emitRex(rexW && width == Width::W64, regField >= 8, false, rmCode >= 8);
    if (twoByteOpcode) emitByte(opcode1);
    emitByte(twoByteOpcode ? opcode2 : opcode1);
    emitModRM(3, regField, static_cast<std::uint8_t>(rmCode));
}

void Encoder::emitMemoryModRM(std::uint8_t regField, const MemoryOperand &memory,
                              Width width, bool rexW, std::uint8_t opcode1,
                              std::uint8_t opcode2, bool twoByteOpcode,
                              std::uint8_t prefix) {
    if (memory.ripRelative && (memory.hasBase || memory.hasIndex))
        throw std::invalid_argument("RIP-relative addressing cannot also use base or index registers");
    if (!memory.ripRelative && !memory.hasBase && !memory.hasIndex)
        throw std::invalid_argument("memory operand requires a base, index, or RIP-relative address");
    if (memory.hasIndex && memory.index == Register::RSP)
        throw std::invalid_argument("RSP cannot be used as an x64 SIB index register");

    std::uint8_t mod = 0;
    std::uint8_t rm = 0;
    bool useSib = false;
    std::uint8_t sib = 0;
    bool rexX = false;
    bool rexB = false;
    bool hasDisp8 = false;
    bool hasDisp32 = false;
    std::int32_t disp = memory.displacement;

    if (memory.ripRelative) {
        mod = 0;
        rm = 5;
        hasDisp32 = true;
    } else if (!memory.hasBase) {
        if (!memory.hasIndex)
            throw std::invalid_argument("invalid x64 memory operand");
        mod = 0;
        rm = 4;
        useSib = true;
        sib = static_cast<std::uint8_t>((scaleBits(memory.scale) << 6) |
              ((regCode(memory.index) & 7) << 3) | 5);
        rexX = regCode(memory.index) >= 8;
        hasDisp32 = true;
    } else {
        const unsigned baseCode = regCode(memory.base);
        const unsigned baseLow = baseCode & 7;
        rexB = baseCode >= 8;
        if (memory.hasIndex) {
            useSib = true;
            rexX = regCode(memory.index) >= 8;
            sib = static_cast<std::uint8_t>((scaleBits(memory.scale) << 6) |
                  ((regCode(memory.index) & 7) << 3) | baseLow);
        } else if (baseLow == 4) {
            useSib = true;
            sib = static_cast<std::uint8_t>((0 << 6) | (4 << 3) | baseLow);
        } else {
            rm = static_cast<std::uint8_t>(baseLow);
        }

        if (disp == 0 && baseLow != 5) {
            mod = 0;
        } else if (fitsInt8(disp)) {
            mod = 1;
            hasDisp8 = true;
        } else {
            mod = 2;
            hasDisp32 = true;
        }
        if (disp == 0 && baseLow == 5) {
            mod = 1;
            hasDisp8 = true;
        }
    }

    if (prefix) emitByte(prefix);
    emitRex(rexW && width == Width::W64, regField >= 8, rexX, rexB);
    if (twoByteOpcode) emitByte(opcode1);
    emitByte(twoByteOpcode ? opcode2 : opcode1);
    emitModRM(mod, regField, useSib ? 4 : rm);
    if (useSib) emitByte(sib);

    if (hasDisp8) {
        emitDisplacement8(disp);
    } else if (hasDisp32) {
        if (!memory.symbol.empty()) emitRelativeSymbol(memory.symbol, disp);
        else emitDisplacement32(disp);
    }
}

void Encoder::nop() { emitByte(0x90); }
void Encoder::int3() { emitByte(0xCC); }
void Encoder::ret() { emitByte(0xC3); }

void Encoder::push(Register reg) {
    const unsigned code = regCode(reg);
    emitRex(false, false, false, code >= 8);
    emitByte(static_cast<std::uint8_t>(0x50 + (code & 7)));
}

void Encoder::pop(Register reg) {
    const unsigned code = regCode(reg);
    emitRex(false, false, false, code >= 8);
    emitByte(static_cast<std::uint8_t>(0x58 + (code & 7)));
}

void Encoder::movImmediate(Register destination, std::uint64_t value, Width width) {
    const unsigned code = regCode(destination);
    emitRex(width == Width::W64, false, false, code >= 8);
    emitByte(static_cast<std::uint8_t>(0xB8 + (code & 7)));
    if (width == Width::W64) emitQword(value);
    else emitDword(static_cast<std::uint32_t>(value));
}

void Encoder::movRegister(Register destination, Register source, Width width) {
    // MOV r/m, r: the destination occupies the ModRM r/m field.
    const unsigned dst = regCode(destination);
    const unsigned src = regCode(source);
    emitRex(width == Width::W64, src >= 8, false, dst >= 8);
    emitByte(0x89);
    emitModRM(3, static_cast<std::uint8_t>(src), static_cast<std::uint8_t>(dst));
}

void Encoder::signExtend32(Register destination, Register source) {
    const unsigned dst = regCode(destination);
    const unsigned src = regCode(source);
    emitRex(true, dst >= 8, false, src >= 8);
    emitByte(0x63); // MOVSXD r64, r/m32.
    emitModRM(3, static_cast<std::uint8_t>(dst), static_cast<std::uint8_t>(src));
}

void Encoder::movLoad(Register destination, const MemoryOperand &source, Width width) {
    emitMemoryModRM(static_cast<std::uint8_t>(regCode(destination)), source,
                    width, true, 0x8B);
}

void Encoder::movStore(const MemoryOperand &destination, Register source, Width width) {
    emitMemoryModRM(static_cast<std::uint8_t>(regCode(source)), destination,
                    width, true, 0x89);
}

void Encoder::lea(Register destination, const MemoryOperand &source) {
    emitMemoryModRM(static_cast<std::uint8_t>(regCode(destination)), source,
                    Width::W64, true, 0x8D);
}

void Encoder::sseRegister(std::uint8_t prefix, std::uint8_t opcode,
                          XmmRegister destination, XmmRegister source) {
    const unsigned dst = static_cast<unsigned>(destination);
    const unsigned src = static_cast<unsigned>(source);
    if (prefix) emitByte(prefix);
    emitRex(false, dst >= 8, false, src >= 8);
    emitByte(0x0F);
    emitByte(opcode);
    emitModRM(3, static_cast<std::uint8_t>(dst), static_cast<std::uint8_t>(src));
}

void Encoder::sseLoad(std::uint8_t prefix, std::uint8_t opcode,
                      XmmRegister destination, const MemoryOperand &source) {
    emitMemoryModRM(static_cast<std::uint8_t>(destination), source,
                    Width::W32, false, 0x0F, opcode, true, prefix);
}

void Encoder::sseStore(std::uint8_t prefix, std::uint8_t opcode,
                       const MemoryOperand &destination, XmmRegister source) {
    emitMemoryModRM(static_cast<std::uint8_t>(source), destination,
                    Width::W32, false, 0x0F, opcode, true, prefix);
}

void Encoder::sseXmmFromGpr(std::uint8_t prefix, std::uint8_t opcode,
                            XmmRegister destination, Register source) {
    const unsigned dst = static_cast<unsigned>(destination);
    const unsigned src = regCode(source);
    if (prefix) emitByte(prefix);
    emitRex(false, dst >= 8, false, src >= 8);
    emitByte(0x0F);
    emitByte(opcode);
    emitModRM(3, static_cast<std::uint8_t>(dst), static_cast<std::uint8_t>(src));
}

void Encoder::sseGprFromXmm(std::uint8_t prefix, std::uint8_t opcode,
                            Register destination, XmmRegister source) {
    const unsigned dst = regCode(destination);
    const unsigned src = static_cast<unsigned>(source);
    if (prefix) emitByte(prefix);
    emitRex(false, src >= 8, false, dst >= 8);
    emitByte(0x0F);
    emitByte(opcode);
    emitModRM(3, static_cast<std::uint8_t>(src), static_cast<std::uint8_t>(dst));
}

void Encoder::binary(BinaryOp operation, Register destination, Register source, Width width) {
    const unsigned dst = regCode(destination);
    const unsigned src = regCode(source);
    std::uint8_t opcode = 0;
    std::uint8_t regField = static_cast<std::uint8_t>(src);
    std::uint8_t rmField = static_cast<std::uint8_t>(dst);
    bool twoByte = false;
    std::uint8_t opcode2 = 0;

    switch (operation) {
    case BinaryOp::Add: opcode = 0x01; break;
    case BinaryOp::Or: opcode = 0x09; break;
    case BinaryOp::And: opcode = 0x21; break;
    case BinaryOp::Sub: opcode = 0x29; break;
    case BinaryOp::Xor: opcode = 0x31; break;
    case BinaryOp::Compare: opcode = 0x39; break;
    case BinaryOp::Test: opcode = 0x85; break;
    case BinaryOp::Multiply:
        opcode = 0x0F; opcode2 = 0xAF; twoByte = true;
        regField = static_cast<std::uint8_t>(dst);
        rmField = static_cast<std::uint8_t>(src);
        break;
    default: throw std::invalid_argument("unsupported x64 binary operation");
    }

    emitRex(width == Width::W64, regField >= 8, false, rmField >= 8);
    if (twoByte) emitByte(opcode);
    emitByte(twoByte ? opcode2 : opcode);
    emitModRM(3, regField, rmField);
}

void Encoder::binaryImmediate(BinaryOp operation, Register destination,
                              std::int32_t immediate, Width width) {
    const unsigned dst = regCode(destination);
    emitRex(width == Width::W64, false, false, dst >= 8);
    emitByte(0x81);
    emitModRM(3, groupFor(operation), static_cast<std::uint8_t>(dst));
    emitDisplacement32(immediate);
}

void Encoder::shiftImmediate(ShiftOp operation, Register destination,
                             std::uint8_t amount, Width width) {
    const unsigned dst = regCode(destination);
    std::uint8_t group = 4;
    switch (operation) {
    case ShiftOp::Left: group = 4; break;
    case ShiftOp::LogicalRight: group = 5; break;
    case ShiftOp::ArithmeticRight: group = 7; break;
    }
    emitRex(width == Width::W64, false, false, dst >= 8);
    emitByte(0xC1);
    emitModRM(3, group, static_cast<std::uint8_t>(dst));
    emitByte(amount);
}

void Encoder::shiftByCl(ShiftOp operation, Register destination, Width width) {
    const unsigned dst = regCode(destination);
    std::uint8_t group = 4;
    switch (operation) {
    case ShiftOp::Left: group = 4; break;
    case ShiftOp::LogicalRight: group = 5; break;
    case ShiftOp::ArithmeticRight: group = 7; break;
    }
    emitRex(width == Width::W64, false, false, dst >= 8);
    emitByte(0xD3);
    emitModRM(3, group, static_cast<std::uint8_t>(dst));
}

void Encoder::negate(Register destination, Width width) {
    const unsigned dst = regCode(destination);
    emitRex(width == Width::W64, false, false, dst >= 8);
    emitByte(0xF7);
    emitModRM(3, 3, static_cast<std::uint8_t>(dst));
}

void Encoder::callRelative(std::int32_t displacement) {
    emitByte(0xE8);
    emitDisplacement32(displacement);
}

void Encoder::jumpRelative(std::int32_t displacement) {
    emitByte(0xE9);
    emitDisplacement32(displacement);
}

void Encoder::callRegister(Register target) {
    const unsigned code = regCode(target);
    emitRex(false, false, false, code >= 8);
    emitByte(0xFF);
    emitModRM(3, 2, static_cast<std::uint8_t>(code));
}

void Encoder::jumpRegister(Register target) {
    const unsigned code = regCode(target);
    emitRex(false, false, false, code >= 8);
    emitByte(0xFF);
    emitModRM(3, 4, static_cast<std::uint8_t>(code));
}

void Encoder::signExtendAccumulator(Width width) {
    if (width == Width::W64) emitRex(true, false, false, false);
    emitByte(0x99); // CDQ for W32, CQO for W64.
}

void Encoder::divideSigned(Register divisor, Width width) {
    const unsigned code = regCode(divisor);
    emitRex(width == Width::W64, false, false, code >= 8);
    emitByte(0xF7);
    emitModRM(3, 7, static_cast<std::uint8_t>(code)); // IDIV r/m32 or r/m64.
}

void Encoder::conditionRelative(Condition condition, std::int32_t displacement) {
    emitByte(0x0F);
    emitByte(static_cast<std::uint8_t>(0x80 + conditionCode(condition)));
    emitDisplacement32(displacement);
}

void Encoder::movSymbol(Register destination, const std::string &symbol, std::int64_t addend) {
    const unsigned code = regCode(destination);
    emitRex(true, false, false, code >= 8);
    emitByte(static_cast<std::uint8_t>(0xB8 + (code & 7)));
    emitAbsoluteSymbol(symbol, addend);
}

void Encoder::callSymbol(const std::string &symbol) {
    // A rel32 call cannot reliably reach a runtime DLL from a separately
    // VirtualAlloc'd module. Load the full address into volatile R11 instead.
    movSymbol(Register::R11, symbol);
    callRegister(Register::R11);
}

void Encoder::jumpSymbol(const std::string &symbol) {
    emitByte(0xE9);
    emitRelativeSymbol(symbol);
}

void Encoder::conditionSymbol(Condition condition, const std::string &symbol) {
    emitByte(0x0F);
    emitByte(static_cast<std::uint8_t>(0x80 + conditionCode(condition)));
    emitRelativeSymbol(symbol);
}

} // namespace x64
} // namespace blitzdx
