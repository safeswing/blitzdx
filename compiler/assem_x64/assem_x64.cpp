#include "../std.h"
#include "../ex.h"
#include "assem_x64.h"
#include "encoder_x64.h"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cctype>
#include <sstream>

namespace {

using blitzdx::x64::BinaryOp;
using blitzdx::x64::Condition;
using blitzdx::x64::Encoder;
using blitzdx::x64::MemoryOperand;
using blitzdx::x64::Register;
using blitzdx::x64::ShiftOp;
using blitzdx::x64::Width;
using blitzdx::x64::XmmRegister;

static std::string trim(const std::string &value) {
    std::size_t first = 0;
    while (first < value.size() && std::isspace(static_cast<unsigned char>(value[first]))) ++first;
    std::size_t last = value.size();
    while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1]))) --last;
    return value.substr(first, last - first);
}

static std::string lower(const std::string &value) {
    std::string result(value);
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(result[i])));
    return result;
}

static bool isIdentifier(const std::string &value) {
    if (value.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(value[0]);
    if (!(std::isalpha(first) || value[0] == '_' || value[0] == '.')) return false;
    for (std::size_t i = 1; i < value.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (!(std::isalnum(ch) || value[i] == '_' || value[i] == '.' || value[i] == '$')) return false;
    }
    return true;
}

static bool parseInteger(const std::string &text, std::int64_t *value) {
    if (!value || text.empty()) return false;
    errno = 0;
    char *end = 0;
    const char *digits = text.c_str();
    if (*digits == '+' || *digits == '-') ++digits;
    const int base = (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) ? 0 : 10;
    const long long parsed = std::strtoll(text.c_str(), &end, base);
    if (errno == ERANGE || end == text.c_str() || *end != '\0') return false;
    *value = static_cast<std::int64_t>(parsed);
    return true;
}

static bool parseRegister(const std::string &name, Register *reg, Width *width) {
    static const char *names64[] = {
        "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
        "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"
    };
    static const char *names32[] = {
        "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi",
        "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"
    };
    const std::string key = lower(name);
    for (unsigned i = 0; i < 16; ++i) {
        if (key == names64[i]) {
            *reg = static_cast<Register>(i);
            *width = Width::W64;
            return true;
        }
        if (key == names32[i]) {
            *reg = static_cast<Register>(i);
            *width = Width::W32;
            return true;
        }
    }
    return false;
}

static bool parseXmmRegister(const std::string &name, XmmRegister *reg) {
    const std::string key = lower(name);
    if (key.size() < 4 || key.substr(0, 3) != "xmm") return false;
    std::int64_t index = 0;
    if (!parseInteger(key.substr(3), &index) || index < 0 || index > 15) return false;
    *reg = static_cast<XmmRegister>(index);
    return true;
}

struct ParsedOperand {
    enum Kind { None, RegisterValue, XmmRegisterValue, ImmediateValue, MemoryValue, SymbolValue } kind;
    Register reg;
    XmmRegister xmm;
    Width width;
    bool hasExplicitWidth;
    std::int64_t immediate;
    MemoryOperand memory;
    std::string symbol;

    ParsedOperand()
        : kind(None), reg(Register::RAX), xmm(XmmRegister::XMM0), width(Width::W64),
          hasExplicitWidth(false), immediate(0), memory(), symbol() {
    }
};

static bool parseMemory(const std::string &source, MemoryOperand *result) {
    if (!result || source.size() < 2 || source[0] != '[' || source[source.size() - 1] != ']')
        return false;

    const std::string expression = trim(source.substr(1, source.size() - 2));
    if (expression.empty()) return false;

    bool hasBase = false;
    bool hasIndex = false;
    bool ripRelative = false;
    Register base = Register::RAX;
    Register index = Register::RAX;
    unsigned scale = 1;
    std::int64_t displacement = 0;
    std::string symbol;

    std::size_t position = 0;
    int sign = 1;
    while (position < expression.size()) {
        while (position < expression.size() && std::isspace(static_cast<unsigned char>(expression[position]))) ++position;
        if (position < expression.size() && (expression[position] == '+' || expression[position] == '-')) {
            sign = expression[position] == '-' ? -1 : 1;
            ++position;
            while (position < expression.size() && std::isspace(static_cast<unsigned char>(expression[position]))) ++position;
        }
        const std::size_t start = position;
        while (position < expression.size() && expression[position] != '+' && expression[position] != '-') ++position;
        std::string term = trim(expression.substr(start, position - start));
        if (term.empty()) return false;

        if (lower(term) == "rip") {
            if (sign < 0 || ripRelative || hasBase || hasIndex) return false;
            ripRelative = true;
        } else {
            const std::size_t multiply = term.find('*');
            const std::string registerName = trim(multiply == std::string::npos ? term : term.substr(0, multiply));
            Register parsedReg = Register::RAX;
            Width parsedWidth = Width::W64;
            if (parseRegister(registerName, &parsedReg, &parsedWidth)) {
                if (parsedWidth != Width::W64 || sign < 0) return false;
                if (multiply != std::string::npos) {
                    std::int64_t parsedScale = 0;
                    if (!parseInteger(trim(term.substr(multiply + 1)), &parsedScale) ||
                        (parsedScale != 1 && parsedScale != 2 && parsedScale != 4 && parsedScale != 8) || hasIndex)
                        return false;
                    hasIndex = true;
                    index = parsedReg;
                    scale = static_cast<unsigned>(parsedScale);
                } else if (!hasBase && !ripRelative) {
                    hasBase = true;
                    base = parsedReg;
                } else if (!hasIndex && !ripRelative) {
                    hasIndex = true;
                    index = parsedReg;
                    scale = 1;
                } else {
                    return false;
                }
            } else {
                std::int64_t parsedNumber = 0;
                if (parseInteger(term, &parsedNumber)) {
                    displacement += sign * parsedNumber;
                } else if (isIdentifier(term) && sign > 0 && symbol.empty() && ripRelative) {
                    symbol = term;
                } else {
                    return false;
                }
            }
        }
        sign = 1;
    }

    if (displacement < INT32_MIN || displacement > INT32_MAX) return false;
    if (ripRelative) {
        if (hasBase || hasIndex) return false;
        if (symbol.empty()) {
            *result = MemoryOperand::RipDisplacement(static_cast<std::int32_t>(displacement));
        } else {
            const std::int32_t addend = static_cast<std::int32_t>(displacement) - 4;
            *result = MemoryOperand::RipRelative(symbol, addend);
        }
    } else if (hasBase && hasIndex) {
        *result = MemoryOperand::BaseIndex(base, index, scale, static_cast<std::int32_t>(displacement));
    } else if (hasBase) {
        *result = MemoryOperand::Base(base, static_cast<std::int32_t>(displacement));
    } else if (hasIndex) {
        *result = MemoryOperand::Index(index, scale, static_cast<std::int32_t>(displacement));
    } else {
        return false;
    }
    return true;
}

static bool parseOperand(const std::string &source, ParsedOperand *operand) {
    if (!operand) return false;
    std::string value = trim(source);
    if (value.empty()) return false;

    const std::size_t space = value.find(' ');
    if (space != std::string::npos) {
        const std::string qualifier = lower(trim(value.substr(0, space)));
        if (qualifier == "dword" || qualifier == "qword") {
            operand->hasExplicitWidth = true;
            operand->width = qualifier == "dword" ? Width::W32 : Width::W64;
            value = trim(value.substr(space + 1));
        } else if (qualifier == "byte" || qualifier == "word") {
            return false; // Byte and 16-bit GPR encodings are deliberately outside X64.13.
        }
    }

    Register reg = Register::RAX;
    Width width = Width::W64;
    XmmRegister xmm = XmmRegister::XMM0;
    if (parseXmmRegister(value, &xmm)) {
        if (operand->hasExplicitWidth) return false;
        operand->kind = ParsedOperand::XmmRegisterValue;
        operand->xmm = xmm;
        return true;
    }
    if (parseRegister(value, &reg, &width)) {
        if (operand->hasExplicitWidth && operand->width != width) return false;
        operand->kind = ParsedOperand::RegisterValue;
        operand->reg = reg;
        operand->width = width;
        return true;
    }

    if (value[0] == '[') {
        if (!parseMemory(value, &operand->memory)) return false;
        operand->kind = ParsedOperand::MemoryValue;
        return true;
    }

    std::int64_t number = 0;
    if (parseInteger(value, &number)) {
        operand->kind = ParsedOperand::ImmediateValue;
        operand->immediate = number;
        return true;
    }

    if (isIdentifier(value)) {
        operand->kind = ParsedOperand::SymbolValue;
        operand->symbol = value;
        return true;
    }
    return false;
}

static std::vector<std::string> splitOperands(const std::string &text) {
    std::vector<std::string> values;
    std::size_t start = 0;
    int bracketDepth = 0;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"' && (i == 0 || text[i - 1] != '\\')) quoted = !quoted;
        if (quoted) continue;
        if (text[i] == '[') ++bracketDepth;
        else if (text[i] == ']') --bracketDepth;
        else if (text[i] == ',' && bracketDepth == 0) {
            values.push_back(trim(text.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (start < text.size() || !trim(text).empty()) values.push_back(trim(text.substr(start)));
    return values;
}

static bool parseCondition(const std::string &suffix, Condition *condition) {
    static const char *names[] = {
        "o", "no", "b", "c", "nae", "ae", "nb", "nc", "e", "z",
        "ne", "nz", "be", "na", "a", "nbe", "s", "ns", "p", "pe",
        "np", "po", "l", "nge", "ge", "nl", "le", "ng", "g", "nle"
    };
    static const Condition values[] = {
        Condition::Overflow, Condition::NotOverflow, Condition::Below, Condition::Below,
        Condition::Below, Condition::AboveOrEqual, Condition::AboveOrEqual,
        Condition::AboveOrEqual, Condition::Equal, Condition::Equal,
        Condition::NotEqual, Condition::NotEqual, Condition::BelowOrEqual,
        Condition::BelowOrEqual, Condition::Above, Condition::Above,
        Condition::Sign, Condition::NotSign, Condition::Parity, Condition::Parity,
        Condition::NotParity, Condition::NotParity, Condition::Less, Condition::Less,
        Condition::GreaterOrEqual, Condition::GreaterOrEqual, Condition::LessOrEqual,
        Condition::LessOrEqual, Condition::Greater, Condition::Greater
    };
    const std::string key = lower(suffix);
    for (std::size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (key == names[i]) {
            *condition = values[i];
            return true;
        }
    }
    return false;
}

static void flushEncoder(Encoder &encoder, Module *module) {
    const std::vector<std::uint8_t> &bytes = encoder.bytes();
    const std::vector<blitzdx::x64::Relocation> &relocations = encoder.relocations();
    std::size_t relocationIndex = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        while (relocationIndex < relocations.size() && relocations[relocationIndex].offset == i) {
            const blitzdx::x64::Relocation &relocation = relocations[relocationIndex];
            const int patchOffset = module->getPC();
            if (patchOffset < 0) throw Ex("x64 module code size exceeds the linker offset range");
            bool added = false;
            if (relocation.kind == blitzdx::x64::RelocationKind::Relative32) {
                added = module->addReloc(relocation.symbol.c_str(), patchOffset, true);
                if (!added) throw Ex("unable to add x64 rel32 relocation");
            } else if (relocation.kind == blitzdx::x64::RelocationKind::Absolute64) {
                added = module->addReloc64(relocation.symbol.c_str(), patchOffset, relocation.addend);
                if (!added) throw Ex("unable to add x64 abs64 relocation");
            } else {
                throw Ex("unsupported x64 relocation kind");
            }
            ++relocationIndex;
        }
        module->emit(bytes[i]);
    }
    if (relocationIndex != relocations.size()) throw Ex("invalid x64 relocation offset");
    encoder.clear();
}

static void emitDirective(const std::string &name, const std::string &operand,
                          Encoder &encoder) {
    const std::string value = trim(operand);
    if (value.empty()) throw Ex("x64 assembler directive requires an operand");

    if (name == ".db" && value.size() >= 2 && value[0] == '"' && value[value.size() - 1] == '"') {
        for (std::size_t i = 1; i + 1 < value.size(); ++i)
            encoder.emitByte(static_cast<std::uint8_t>(value[i]));
        return;
    }

    std::int64_t number = 0;
    if (!parseInteger(value, &number)) {
        if (name == ".dq" && isIdentifier(value)) {
            encoder.emitAbsoluteSymbol(value);
            return;
        }
        throw Ex("x64 data directive requires a numeric value or a symbol for .dq");
    }
    if (name == ".db") {
        if (number < -128 || number > 255) throw Ex(".db value is out of range");
        encoder.emitByte(static_cast<std::uint8_t>(number));
    } else if (name == ".dw") {
        if (number < -32768 || number > 65535) throw Ex(".dw value is out of range");
        encoder.emitWord(static_cast<std::uint16_t>(number));
    } else if (name == ".dd") {
        if (number < INT32_MIN || number > static_cast<std::int64_t>(UINT32_MAX))
            throw Ex(".dd value is out of range");
        encoder.emitDword(static_cast<std::uint32_t>(number));
    } else if (name == ".dq") {
        encoder.emitQword(static_cast<std::uint64_t>(number));
    } else if (name == ".align") {
        if (number <= 0 || number > 4096 || (number & (number - 1)) != 0)
            throw Ex(".align requires a power of two between 1 and 4096");
        // Alignment is calculated against the current module PC by the caller.
        throw Ex("internal error: .align must be handled by the module");
    } else {
        throw Ex("unrecognized x64 assembler directive");
    }
}

static void assembleInstruction(const std::string &name,
                                const std::vector<std::string> &rawOperands,
                                Encoder &encoder) {
    const bool isShift = name == "shl" || name == "sal" || name == "shr" || name == "sar";
    if (isShift && rawOperands.size() == 2 && lower(trim(rawOperands[1])) == "cl") {
        ParsedOperand destination;
        if (!parseOperand(rawOperands[0], &destination) ||
            destination.kind != ParsedOperand::RegisterValue)
            throw Ex("shift requires a register destination and CL");
        const ShiftOp operation = (name == "shl" || name == "sal") ? ShiftOp::Left :
                                  (name == "shr" ? ShiftOp::LogicalRight : ShiftOp::ArithmeticRight);
        encoder.shiftByCl(operation, destination.reg, destination.width);
        return;
    }

    std::vector<ParsedOperand> operands;
    for (std::size_t i = 0; i < rawOperands.size(); ++i) {
        ParsedOperand parsed;
        if (!parseOperand(rawOperands[i], &parsed)) throw Ex("invalid x64 assembler operand: " + rawOperands[i]);
        operands.push_back(parsed);
    }

    if (name == "movss") {
        if (operands.size() != 2) throw Ex("movss requires two operands");
        if (operands[0].kind == ParsedOperand::XmmRegisterValue &&
            operands[1].kind == ParsedOperand::XmmRegisterValue) {
            encoder.sseRegister(0xF3, 0x10, operands[0].xmm, operands[1].xmm);
        } else if (operands[0].kind == ParsedOperand::XmmRegisterValue &&
                   operands[1].kind == ParsedOperand::MemoryValue &&
                   (!operands[1].hasExplicitWidth || operands[1].width == Width::W32)) {
            encoder.sseLoad(0xF3, 0x10, operands[0].xmm, operands[1].memory);
        } else if (operands[0].kind == ParsedOperand::MemoryValue &&
                   (!operands[0].hasExplicitWidth || operands[0].width == Width::W32) &&
                   operands[1].kind == ParsedOperand::XmmRegisterValue) {
            encoder.sseStore(0xF3, 0x11, operands[0].memory, operands[1].xmm);
        } else throw Ex("unsupported movss operands");
        return;
    }

    if (name == "addss" || name == "subss" || name == "mulss" || name == "divss") {
        if (operands.size() != 2 ||
            operands[0].kind != ParsedOperand::XmmRegisterValue ||
            operands[1].kind != ParsedOperand::XmmRegisterValue)
            throw Ex(name + " requires two XMM registers");
        const std::uint8_t opcode = name == "addss" ? 0x58 : name == "subss" ? 0x5C :
                                   name == "mulss" ? 0x59 : 0x5E;
        encoder.sseRegister(0xF3, opcode, operands[0].xmm, operands[1].xmm);
        return;
    }

    if (name == "xorps") {
        if (operands.size() != 2 ||
            operands[0].kind != ParsedOperand::XmmRegisterValue ||
            operands[1].kind != ParsedOperand::XmmRegisterValue)
            throw Ex("xorps requires two XMM registers");
        encoder.sseRegister(0, 0x57, operands[0].xmm, operands[1].xmm);
        return;
    }

    if (name == "ucomiss") {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::XmmRegisterValue)
            throw Ex("ucomiss requires an XMM destination and a register or memory source");
        if (operands[1].kind == ParsedOperand::XmmRegisterValue) {
            encoder.sseRegister(0, 0x2E, operands[0].xmm, operands[1].xmm);
        } else if (operands[1].kind == ParsedOperand::MemoryValue &&
                   (!operands[1].hasExplicitWidth || operands[1].width == Width::W32)) {
            encoder.sseLoad(0, 0x2E, operands[0].xmm, operands[1].memory);
        } else throw Ex("unsupported ucomiss source operand");
        return;
    }

    if (name == "movd") {
        if (operands.size() != 2) throw Ex("movd requires two operands");
        if (operands[0].kind == ParsedOperand::XmmRegisterValue &&
            operands[1].kind == ParsedOperand::RegisterValue && operands[1].width == Width::W32) {
            encoder.sseXmmFromGpr(0x66, 0x6E, operands[0].xmm, operands[1].reg);
        } else if (operands[0].kind == ParsedOperand::RegisterValue && operands[0].width == Width::W32 &&
                   operands[1].kind == ParsedOperand::XmmRegisterValue) {
            encoder.sseGprFromXmm(0x66, 0x7E, operands[0].reg, operands[1].xmm);
        } else throw Ex("movd requires one XMM register and one 32-bit GPR");
        return;
    }

    if (name == "cvtsi2ss") {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::XmmRegisterValue ||
            operands[1].kind != ParsedOperand::RegisterValue || operands[1].width != Width::W32)
            throw Ex("cvtsi2ss requires an XMM destination and a 32-bit GPR source");
        encoder.sseXmmFromGpr(0xF3, 0x2A, operands[0].xmm, operands[1].reg);
        return;
    }

    if (name == "cvttss2si") {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::RegisterValue ||
            operands[0].width != Width::W32 || operands[1].kind != ParsedOperand::XmmRegisterValue)
            throw Ex("cvttss2si requires a 32-bit GPR destination and an XMM source");
        encoder.sseGprFromXmm(0xF3, 0x2C, operands[0].reg, operands[1].xmm);
        return;
    }

    if (name == "nop" && operands.empty()) { encoder.nop(); return; }
    if (name == "int3" && operands.empty()) { encoder.int3(); return; }
    if (name == "ret" && operands.empty()) { encoder.ret(); return; }
    if ((name == "push" || name == "pop") && operands.size() == 1 &&
        operands[0].kind == ParsedOperand::RegisterValue && operands[0].width == Width::W64) {
        if (name == "push") encoder.push(operands[0].reg);
        else encoder.pop(operands[0].reg);
        return;
    }

    if (name == "call" || name == "jmp") {
        if (operands.size() != 1) throw Ex(name + " requires one operand");
        if (operands[0].kind == ParsedOperand::SymbolValue) {
            if (name == "call") encoder.callSymbol(operands[0].symbol);
            else encoder.jumpSymbol(operands[0].symbol);
        } else if (operands[0].kind == ParsedOperand::ImmediateValue) {
            if (operands[0].immediate < INT32_MIN || operands[0].immediate > INT32_MAX)
                throw Ex("relative branch displacement is out of range");
            if (name == "call") encoder.callRelative(static_cast<std::int32_t>(operands[0].immediate));
            else encoder.jumpRelative(static_cast<std::int32_t>(operands[0].immediate));
        } else if (operands[0].kind == ParsedOperand::RegisterValue && operands[0].width == Width::W64) {
            if (name == "call") encoder.callRegister(operands[0].reg);
            else encoder.jumpRegister(operands[0].reg);
        } else throw Ex(name + " requires a symbol, rel32 displacement, or 64-bit register");
        return;
    }

    if ((name == "cdq" || name == "cqo") && operands.empty()) {
        encoder.signExtendAccumulator(name == "cdq" ? Width::W32 : Width::W64);
        return;
    }
    if (name == "idiv" && operands.size() == 1 && operands[0].kind == ParsedOperand::RegisterValue) {
        encoder.divideSigned(operands[0].reg, operands[0].width);
        return;
    }

    if (name.size() > 1 && name[0] == 'j') {
        Condition condition;
        if (parseCondition(name.substr(1), &condition)) {
            if (operands.size() != 1) throw Ex("conditional branch requires one operand");
            if (operands[0].kind == ParsedOperand::SymbolValue)
                encoder.conditionSymbol(condition, operands[0].symbol);
            else if (operands[0].kind == ParsedOperand::ImmediateValue &&
                     operands[0].immediate >= INT32_MIN && operands[0].immediate <= INT32_MAX)
                encoder.conditionRelative(condition, static_cast<std::int32_t>(operands[0].immediate));
            else throw Ex("conditional branch requires a symbol or rel32 displacement");
            return;
        }
    }

    if (name == "mov") {
        if (operands.size() != 2) throw Ex("mov requires two operands");
        const ParsedOperand &dst = operands[0];
        const ParsedOperand &src = operands[1];
        if (dst.kind == ParsedOperand::RegisterValue && src.kind == ParsedOperand::RegisterValue) {
            if (dst.width != src.width) throw Ex("mov register widths do not match");
            encoder.movRegister(dst.reg, src.reg, dst.width);
        } else if (dst.kind == ParsedOperand::RegisterValue && src.kind == ParsedOperand::ImmediateValue) {
            if (dst.width == Width::W32 && (src.immediate < INT32_MIN || src.immediate > UINT32_MAX))
                throw Ex("32-bit mov immediate is out of range");
            encoder.movImmediate(dst.reg, static_cast<std::uint64_t>(src.immediate), dst.width);
        } else if (dst.kind == ParsedOperand::RegisterValue && src.kind == ParsedOperand::MemoryValue) {
            if (src.hasExplicitWidth && src.width != dst.width) throw Ex("mov memory width does not match register");
            encoder.movLoad(dst.reg, src.memory, dst.width);
        } else if (dst.kind == ParsedOperand::MemoryValue && src.kind == ParsedOperand::RegisterValue) {
            if (dst.hasExplicitWidth && dst.width != src.width) throw Ex("mov memory width does not match register");
            encoder.movStore(dst.memory, src.reg, src.width);
        } else {
            throw Ex("unsupported x64 mov operand combination");
        }
        return;
    }

    if (name == "movsxd") {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::RegisterValue ||
            operands[0].width != Width::W64 || operands[1].kind != ParsedOperand::RegisterValue ||
            operands[1].width != Width::W32)
            throw Ex("movsxd requires a 64-bit destination and a 32-bit register source");
        encoder.signExtend32(operands[0].reg, operands[1].reg);
        return;
    }

    if (name == "lea") {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::RegisterValue ||
            operands[0].width != Width::W64 || operands[1].kind != ParsedOperand::MemoryValue)
            throw Ex("lea requires a 64-bit destination register and a memory address");
        encoder.lea(operands[0].reg, operands[1].memory);
        return;
    }

    if (name == "neg") {
        if (operands.size() != 1 || operands[0].kind != ParsedOperand::RegisterValue)
            throw Ex("neg requires one register operand");
        encoder.negate(operands[0].reg, operands[0].width);
        return;
    }

    if (isShift) {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::RegisterValue ||
            operands[1].kind != ParsedOperand::ImmediateValue ||
            operands[1].immediate < 0 || operands[1].immediate > 255)
            throw Ex("shift requires a register and an 8-bit immediate");
        const ShiftOp op = (name == "shl" || name == "sal") ? ShiftOp::Left :
                           (name == "shr" ? ShiftOp::LogicalRight : ShiftOp::ArithmeticRight);
        encoder.shiftImmediate(op, operands[0].reg,
                               static_cast<std::uint8_t>(operands[1].immediate), operands[0].width);
        return;
    }

    BinaryOp operation;
    bool isBinary = true;
    if (name == "add") operation = BinaryOp::Add;
    else if (name == "sub") operation = BinaryOp::Sub;
    else if (name == "and") operation = BinaryOp::And;
    else if (name == "or") operation = BinaryOp::Or;
    else if (name == "xor") operation = BinaryOp::Xor;
    else if (name == "cmp") operation = BinaryOp::Compare;
    else if (name == "test") operation = BinaryOp::Test;
    else if (name == "imul") operation = BinaryOp::Multiply;
    else isBinary = false;

    if (isBinary) {
        if (operands.size() != 2 || operands[0].kind != ParsedOperand::RegisterValue)
            throw Ex(name + " requires a register destination and a source operand");
        if (operands[1].kind == ParsedOperand::RegisterValue) {
            if (operands[0].width != operands[1].width) throw Ex("x64 operand widths do not match");
            encoder.binary(operation, operands[0].reg, operands[1].reg, operands[0].width);
        } else if (operands[1].kind == ParsedOperand::ImmediateValue &&
                   operation != BinaryOp::Test && operation != BinaryOp::Multiply) {
            if (operands[1].immediate < INT32_MIN || operands[1].immediate > INT32_MAX)
                throw Ex("x64 arithmetic immediate must fit in a signed 32-bit value");
            encoder.binaryImmediate(operation, operands[0].reg,
                                    static_cast<std::int32_t>(operands[1].immediate), operands[0].width);
        } else {
            throw Ex("unsupported x64 source operand for " + name);
        }
        return;
    }

    throw Ex("unsupported x64 instruction: " + name);
}

} // namespace

Assem_x64::Assem_x64(std::istream &in, Module *mod)
    : Assem(in, mod) {
}

void Assem_x64::assemble() {
    if (!mod) throw Ex("x64 assembler has no output module");

    Encoder encoder;
    std::string line;
    bool unwindFunctionOpen = false;
    int unwindBeginOffset = 0;
    int unwindFrameBytes = 0;
    while (std::getline(in, line)) {
        try {
            // Strip comments, but leave semicolons inside quoted data strings intact.
            bool quoted = false;
            std::size_t comment = std::string::npos;
            for (std::size_t i = 0; i < line.size(); ++i) {
                if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
                else if (line[i] == ';' && !quoted) { comment = i; break; }
            }
            if (comment != std::string::npos) line.erase(comment);
            if (trim(line).empty()) continue;

            const bool labelAtStart = !line.empty() && !std::isspace(static_cast<unsigned char>(line[0]));
            if (labelAtStart) {
                std::size_t end = 0;
                while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end])) && line[end] != ':') ++end;
                std::string label = line.substr(0, end);
                std::size_t rest = end;
                if (rest < line.size() && line[rest] == ':') ++rest;
                if (label.empty() || !isIdentifier(label)) throw Ex("invalid x64 label");
                if (!mod->addSymbol(label.c_str(), mod->getPC())) throw Ex("duplicate x64 label");
                line = trim(line.substr(rest));
                if (line.empty()) continue;
            } else {
                line = trim(line);
            }

            std::size_t nameEnd = 0;
            while (nameEnd < line.size() && !std::isspace(static_cast<unsigned char>(line[nameEnd]))) ++nameEnd;
            const std::string name = lower(line.substr(0, nameEnd));
            const std::string operandText = trim(line.substr(nameEnd));

            if (!name.empty() && name[0] == '.') {
                if (name == ".x64_unwind_begin") {
                    std::int64_t frameBytes = 0;
                    if (unwindFunctionOpen || !parseInteger(operandText, &frameBytes) ||
                        frameBytes < 0 || frameBytes > INT32_MAX || (frameBytes & 15) != 0)
                        throw Ex("invalid or nested .x64_unwind_begin directive");
                    unwindBeginOffset = mod->getPC();
                    if (unwindBeginOffset < 0) throw Ex("x64 module code size exceeds the linker offset range");
                    unwindFrameBytes = static_cast<int>(frameBytes);
                    unwindFunctionOpen = true;
                } else if (name == ".x64_unwind_end") {
                    if (!operandText.empty() || !unwindFunctionOpen)
                        throw Ex(".x64_unwind_end has no matching .x64_unwind_begin");
                    const int endOffset = mod->getPC();
                    if (endOffset <= unwindBeginOffset ||
                        !mod->addFunctionUnwind(unwindBeginOffset, endOffset, unwindFrameBytes))
                        throw Ex("unable to record x64 function unwind metadata");
                    unwindFunctionOpen = false;
                } else if (name == ".align") {
                    std::int64_t alignment = 0;
                    if (!parseInteger(operandText, &alignment) || alignment <= 0 || alignment > 4096 ||
                        (alignment & (alignment - 1)) != 0)
                        throw Ex(".align requires a power of two between 1 and 4096");
                    const int pc = mod->getPC();
                    const int padding = static_cast<int>((alignment - (pc % alignment)) % alignment);
                    for (int i = 0; i < padding; ++i) mod->emit(0x90);
                } else {
                    std::vector<std::string> directiveOperands = splitOperands(operandText);
                    if (directiveOperands.empty()) throw Ex("x64 assembler directive requires an operand");
                    for (std::size_t i = 0; i < directiveOperands.size(); ++i) {
                        emitDirective(name, directiveOperands[i], encoder);
                        flushEncoder(encoder, mod);
                    }
                }
                continue;
            }

            std::vector<std::string> rawOperands = splitOperands(operandText);
            if (operandText.empty()) rawOperands.clear();
            assembleInstruction(name, rawOperands, encoder);
            flushEncoder(encoder, mod);
        } catch (const Ex &error) {
            throw Ex(line + " : " + error.ex);
        } catch (const std::exception &error) {
            throw Ex(line + " : " + error.what());
        }
    }
    if (unwindFunctionOpen) throw Ex("x64 assembler reached EOF inside an unwind-described function");
}
