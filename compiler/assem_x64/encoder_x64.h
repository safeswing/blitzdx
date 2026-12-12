#ifndef BLITZDX_ENCODER_X64_H
#define BLITZDX_ENCODER_X64_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace blitzdx {
namespace x64 {

enum class Register : std::uint8_t {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3,
    RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8 = 8, R9 = 9, R10 = 10, R11 = 11,
    R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

enum class XmmRegister : std::uint8_t {
    XMM0 = 0, XMM1 = 1, XMM2 = 2, XMM3 = 3,
    XMM4 = 4, XMM5 = 5, XMM6 = 6, XMM7 = 7,
    XMM8 = 8, XMM9 = 9, XMM10 = 10, XMM11 = 11,
    XMM12 = 12, XMM13 = 13, XMM14 = 14, XMM15 = 15
};

enum class Width : std::uint8_t {
    W32 = 4,
    W64 = 8
};

enum class BinaryOp : std::uint8_t {
    Add, Sub, And, Or, Xor, Compare, Test, Multiply
};

enum class ShiftOp : std::uint8_t {
    Left, LogicalRight, ArithmeticRight
};

enum class Condition : std::uint8_t {
    Overflow = 0, NotOverflow = 1,
    Below = 2, AboveOrEqual = 3,
    Equal = 4, NotEqual = 5,
    BelowOrEqual = 6, Above = 7,
    Sign = 8, NotSign = 9,
    Parity = 10, NotParity = 11,
    Less = 12, GreaterOrEqual = 13,
    LessOrEqual = 14, Greater = 15
};

struct MemoryOperand {
    bool hasBase;
    Register base;
    bool hasIndex;
    Register index;
    unsigned scale;
    bool ripRelative;
    std::int32_t displacement;
    std::string symbol;

    MemoryOperand();
    static MemoryOperand Base(Register base, std::int32_t displacement = 0);
    static MemoryOperand BaseIndex(Register base, Register index, unsigned scale,
                                   std::int32_t displacement = 0);
    static MemoryOperand Index(Register index, unsigned scale,
                               std::int32_t displacement = 0);
    static MemoryOperand RipRelative(const std::string &symbol,
                                     std::int32_t addend = -4);
    static MemoryOperand RipDisplacement(std::int32_t displacement);
};

enum class RelocationKind : std::uint8_t {
    Relative32,
    Absolute64
};

struct Relocation {
    RelocationKind kind;
    std::size_t offset;       // Offset of the relocation field in the emitted byte stream.
    std::string symbol;
    std::int64_t addend;
};

class Encoder {
public:
    const std::vector<std::uint8_t> &bytes() const;
    const std::vector<Relocation> &relocations() const;
    void clear();

    void nop();
    void int3();
    void ret();
    void push(Register reg);
    void pop(Register reg);

    void movImmediate(Register destination, std::uint64_t value, Width width);
    void movRegister(Register destination, Register source, Width width);
    void signExtend32(Register destination, Register source);
    void movLoad(Register destination, const MemoryOperand &source, Width width);
    void movStore(const MemoryOperand &destination, Register source, Width width);
    void lea(Register destination, const MemoryOperand &source);

    void sseRegister(std::uint8_t prefix, std::uint8_t opcode,
                     XmmRegister destination, XmmRegister source);
    void sseLoad(std::uint8_t prefix, std::uint8_t opcode,
                 XmmRegister destination, const MemoryOperand &source);
    void sseStore(std::uint8_t prefix, std::uint8_t opcode,
                  const MemoryOperand &destination, XmmRegister source);
    void sseXmmFromGpr(std::uint8_t prefix, std::uint8_t opcode,
                       XmmRegister destination, Register source);
    void sseGprFromXmm(std::uint8_t prefix, std::uint8_t opcode,
                       Register destination, XmmRegister source);

    void binary(BinaryOp operation, Register destination, Register source, Width width);
    void binaryImmediate(BinaryOp operation, Register destination,
                         std::int32_t immediate, Width width);
    void shiftImmediate(ShiftOp operation, Register destination,
                        std::uint8_t amount, Width width);
    void shiftByCl(ShiftOp operation, Register destination, Width width);
    void negate(Register destination, Width width);

    void callRelative(std::int32_t displacement);
    void jumpRelative(std::int32_t displacement);
    void callRegister(Register target);
    void jumpRegister(Register target);
    void signExtendAccumulator(Width width);
    void divideSigned(Register divisor, Width width);
    void conditionRelative(Condition condition, std::int32_t displacement);
    void callSymbol(const std::string &symbol);
    void jumpSymbol(const std::string &symbol);
    void conditionSymbol(Condition condition, const std::string &symbol);

    void emitByte(std::uint8_t value);
    void emitWord(std::uint16_t value);
    void emitDword(std::uint32_t value);
    void emitQword(std::uint64_t value);
    void emitAbsoluteSymbol(const std::string &symbol, std::int64_t addend = 0);
    void emitRelativeSymbol(const std::string &symbol, std::int32_t addend = -4);
    void movSymbol(Register destination, const std::string &symbol, std::int64_t addend = 0);

private:
    std::vector<std::uint8_t> code_;
    std::vector<Relocation> relocations_;

    void emitRex(bool w, bool r, bool x, bool b, bool force = false);
    void emitModRM(std::uint8_t mod, std::uint8_t reg, std::uint8_t rm);
    void emitMemoryModRM(std::uint8_t regField, const MemoryOperand &memory,
                         Width width, bool rexW, std::uint8_t opcode1,
                         std::uint8_t opcode2 = 0, bool twoByteOpcode = false,
                         std::uint8_t prefix = 0);
    void emitRegisterModRM(std::uint8_t regField, Register rm, Width width,
                           std::uint8_t opcode1, std::uint8_t opcode2 = 0,
                           bool twoByteOpcode = false, bool rexW = true);
    void emitDisplacement8(std::int32_t value);
    void emitDisplacement32(std::int32_t value);
};

} // namespace x64
} // namespace blitzdx

#endif
