#include "../std.h"
#include "../ex.h"
#include "codegen_x64.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace {

static std::string numberText(int value) {
    std::ostringstream stream;
    stream << value;
    return stream.str();
}

static std::string displacementText(int displacement) {
    if (displacement < 0) return "-" + numberText(-displacement);
    if (displacement > 0) return "+" + numberText(displacement);
    return std::string();
}

static bool isPointerKind(TNodeValueKind kind) {
    return kind == TVK_POINTER || kind == TVK_ADDRESS;
}

static bool isDirectVariableSlot(const TNode *address) {
    return address && (address->op == IR_LOCAL || address->op == IR_GLOBAL);
}

static const char *parameterRegister(int index, bool wide) {
    static const char *wideNames[] = { "rcx", "rdx", "r8", "r9" };
    static const char *dwordNames[] = { "ecx", "edx", "r8d", "r9d" };
    if (index < 0 || index >= 4) return 0;
    return wide ? wideNames[index] : dwordNames[index];
}

static const char *parameterXmmRegister(int index) {
    static const char *names[] = { "xmm0", "xmm1", "xmm2", "xmm3" };
    if (index < 0 || index >= 4) return 0;
    return names[index];
}

static const char *conditionSuffix(int opcode) {
    switch (opcode) {
    case IR_SETEQ: return "e";
    case IR_SETNE: return "ne";
    case IR_SETLT: return "l";
    case IR_SETGT: return "g";
    case IR_SETLE: return "le";
    case IR_SETGE: return "ge";
    default: return 0;
    }
}

} // namespace

Codegen_x64::Codegen_x64(std::ostream &out, bool debug)
    : Codegen(out, debug), inCode(false), functionLabel(), logicalFrameSize(0),
      tempDepth(0), maxTempDepth(0), labelCounter(0), parameterKinds(),
      returnKind(TVK_UNKNOWN), codeFragments(), dataFragments() {
}

void Codegen_x64::enter(const std::string &label, int frameSize) {
    const std::vector<TNodeValueKind> noParameters;
    enter(label, frameSize, noParameters);
}

void Codegen_x64::enter(const std::string &label, int frameSize,
                        const std::vector<TNodeValueKind> &paramKinds) {
    enter(label, frameSize, paramKinds, TVK_UNKNOWN);
}

void Codegen_x64::enter(const std::string &label, int frameSize,
                        const std::vector<TNodeValueKind> &paramKinds,
                        TNodeValueKind functionReturnKind) {
    if (inCode) throw Ex("x64 code generator received nested function entry");
    if (frameSize < 0) throw Ex("x64 function frame size cannot be negative");

    inCode = true;
    functionLabel = label;
    logicalFrameSize = frameSize;
    parameterKinds = paramKinds;
    returnKind = functionReturnKind;
    tempDepth = 0;
    maxTempDepth = 0;
    codeFragments.clear();
}

void Codegen_x64::emit(const std::string &text) {
    codeFragments.push_back(text);
}

void Codegen_x64::emitLabel(const std::string &text) {
    codeFragments.push_back(text + "\n");
}

std::string Codegen_x64::makeLabel(const char *prefix) {
    ++labelCounter;
    return std::string("__x64_") + prefix + "_" + numberText(static_cast<int>(labelCounter));
}

int Codegen_x64::allocateTemp() {
    const int slot = tempDepth++;
    if (tempDepth > maxTempDepth) maxTempDepth = tempDepth;
    return slot;
}

void Codegen_x64::releaseTemp() {
    if (tempDepth <= 0) throw Ex("x64 temporary stack underflow");
    --tempDepth;
}

int Codegen_x64::parameterDisplacement(int parameterIndex) const {
    if (parameterIndex < 0 || parameterIndex >= static_cast<int>(parameterKinds.size()))
        throw Ex("x64 parameter index is outside the function signature");
    return logicalFrameSize * 2 + 8 + parameterIndex * 8;
}

int Codegen_x64::localDisplacement(int logicalOffset) const {
    if (logicalOffset == 0) return 0;
    if (logicalOffset < 0) {
        if ((-logicalOffset) % 4 != 0) throw Ex("x64 local offset is not aligned to a Blitz value slot");
        const int slot = (-logicalOffset) / 4;
        if (slot * 4 > logicalFrameSize) throw Ex("x64 local offset exceeds the declared local frame");
        // X64.14 gives each logical four-byte local an eight-byte home. This
        // keeps pointer locals from overlapping adjacent scalar locals while
        // preserving the existing x86 IR offsets.
        return slot * 8;
    }
    if (logicalOffset < 20 || (logicalOffset - 20) % 4 != 0)
        throw Ex("x64 positive local offset is not a supported parameter slot");
    return parameterDisplacement((logicalOffset - 20) / 4);
}

int Codegen_x64::tempDisplacement(int slot) const {
    if (slot < 0 || slot >= maxTempDepth) throw Ex("invalid x64 temporary slot");
    return logicalFrameSize * 2 + static_cast<int>(parameterKinds.size()) * 8 + 8 + slot * 8;
}

std::string Codegen_x64::memoryOperand(int displacement, const char *base) const {
    return std::string("[") + base + displacementText(-displacement) + "]";
}

void Codegen_x64::compileAddress(TNode *node) {
    if (!node) throw Ex("x64 backend received a null address expression");
    switch (node->op) {
    case IR_LOCAL: {
        const int displacement = localDisplacement(node->iconst);
        emit(std::string("\tlea rax,") + memoryOperand(displacement) + "\n");
        return;
    }
    case IR_GLOBAL:
        if (node->sconst.empty()) throw Ex("x64 global address has an empty symbol name");
        emit(std::string("\tlea rax,[rip+") + node->sconst + "]\n");
        return;
    case IR_ARG:
        // IR_ARG is normally consumed while lowering an IR_CALL argument list.
        // The fallback is useful only for explicit outgoing stack arguments.
        emit(std::string("\tlea rax,[rsp+32+") + numberText(node->iconst) + "]\n");
        return;
    default:
        compileValue(node);
        return;
    }
}

void Codegen_x64::compileIntegerBinary(TNode *node) {
    if (!node || !node->l || !node->r) throw Ex("x64 binary expression is missing an operand");
    if (node->l->valueKind == TVK_FLOAT32 || node->r->valueKind == TVK_FLOAT32)
        throw Ex("X64.14 integer operation received a floating-point operand");

    const int leftSlot = allocateTemp();
    if (node->op == IR_ADD && node->valueKind == TVK_ADDRESS &&
        isPointerKind(node->l->valueKind) && isPointerKind(node->r->valueKind)) {
        releaseTemp();
        throw Ex("x64 pointer addition cannot combine two address operands");
    }
    if (node->op == IR_ADD && node->valueKind == TVK_ADDRESS &&
        !isPointerKind(node->l->valueKind) && isPointerKind(node->r->valueKind)) {
        compileValue(node->l);
        emit("\tmovsxd rcx,eax\n");
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rcx\n");
        compileValue(node->r);
        emit(std::string("\tmov rcx,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
        emit("\tadd rax,rcx\n");
        releaseTemp();
        return;
    }
    if (node->op == IR_ADD && node->valueKind == TVK_ADDRESS &&
        !isPointerKind(node->l->valueKind)) {
        releaseTemp();
        throw Ex("x64 pointer addition requires exactly one address operand");
    }
    compileValue(node->l);
    emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rax\n");
    compileValue(node->r);
    if (node->op == IR_ADD && node->valueKind == TVK_ADDRESS) emit("\tmovsxd rcx,eax\n");
    else emit("\tmov ecx,eax\n");
    emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");

    switch (node->op) {
    case IR_ADD:
        emit(node->valueKind == TVK_ADDRESS ? "\tadd rax,rcx\n" : "\tadd eax,ecx\n");
        break;
    case IR_SUB: emit("\tsub eax,ecx\n"); break;
    case IR_MUL: emit("\timul eax,ecx\n"); break;
    case IR_DIV:
    case IR_MOD:
        emit("\tcdq\n\tidiv ecx\n");
        if (node->op == IR_MOD) emit("\tmov eax,edx\n");
        break;
    case IR_AND: emit("\tand eax,ecx\n"); break;
    case IR_OR: emit("\tor eax,ecx\n"); break;
    case IR_XOR: emit("\txor eax,ecx\n"); break;
    default:
        releaseTemp();
        throw Ex("unsupported x64 integer binary opcode");
    }
    releaseTemp();
}

void Codegen_x64::compileComparison(TNode *node) {
    if (!node || !node->l || !node->r) throw Ex("x64 comparison is missing an operand");
    if (node->l->valueKind == TVK_FLOAT32 || node->r->valueKind == TVK_FLOAT32) {
        compileFloatComparison(node);
        return;
    }

    const int leftSlot = allocateTemp();
    compileValue(node->l);
    emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rax\n");
    compileValue(node->r);
    const bool equality = node->op == IR_SETEQ || node->op == IR_SETNE;
    emit(equality ? "\tmov rcx,rax\n" : "\tmov ecx,eax\n");
    emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
    emit(equality ? "\tcmp rax,rcx\n" : "\tcmp eax,ecx\n");
    releaseTemp();

    const char *condition = conditionSuffix(node->op);
    if (!condition) throw Ex("unsupported x64 comparison opcode");
    const std::string trueLabel = makeLabel("cmp_true");
    const std::string endLabel = makeLabel("cmp_end");
    emit("\tmov eax,0\n");
    emit(std::string("\tj") + condition + " " + trueLabel + "\n");
    emit(std::string("\tjmp ") + endLabel + "\n");
    emitLabel(trueLabel);
    emit("\tmov eax,1\n");
    emitLabel(endLabel);
}

void Codegen_x64::compileFloatComparison(TNode *node) {
    if (node->l->valueKind != TVK_FLOAT32 || node->r->valueKind != TVK_FLOAT32)
        throw Ex("x64 floating-point comparisons require both operands to be single precision");

    const int leftSlot = allocateTemp();
    compileValue(node->l);
    emit(std::string("\tmovss dword ") + memoryOperand(tempDisplacement(leftSlot)) + ",xmm0\n");
    compileValue(node->r);
    emit(std::string("\tmovss xmm1,dword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
    emit("\tucomiss xmm1,xmm0\n");
    releaseTemp();

    const std::string trueLabel = makeLabel("fcmp_true");
    const std::string falseLabel = makeLabel("fcmp_false");
    const std::string endLabel = makeLabel("fcmp_end");
    switch (node->op) {
    case IR_FSETEQ:
        emit(std::string("\tjp ") + falseLabel + "\n\tje " + trueLabel + "\n");
        break;
    case IR_FSETNE:
        emit(std::string("\tjp ") + trueLabel + "\n\tjne " + trueLabel + "\n");
        break;
    case IR_FSETLT:
        emit(std::string("\tjp ") + falseLabel + "\n\tjb " + trueLabel + "\n");
        break;
    case IR_FSETGT:
        emit(std::string("\tja ") + trueLabel + "\n");
        break;
    case IR_FSETLE:
        emit(std::string("\tjp ") + falseLabel + "\n\tjbe " + trueLabel + "\n");
        break;
    case IR_FSETGE:
        emit(std::string("\tjae ") + trueLabel + "\n");
        break;
    default:
        throw Ex("unsupported x64 floating-point comparison opcode");
    }
    emit(std::string("\tjmp ") + falseLabel + "\n");
    emitLabel(trueLabel);
    emit("\tmov eax,1\n");
    emit(std::string("\tjmp ") + endLabel + "\n");
    emitLabel(falseLabel);
    emit("\tmov eax,0\n");
    emitLabel(endLabel);
}

void Codegen_x64::compileFloatBinary(TNode *node) {
    if (!node || !node->l || !node->r ||
        node->l->valueKind != TVK_FLOAT32 || node->r->valueKind != TVK_FLOAT32)
        throw Ex("x64 floating-point arithmetic requires two single-precision operands");

    const int leftSlot = allocateTemp();
    compileValue(node->l);
    emit(std::string("\tmovss dword ") + memoryOperand(tempDisplacement(leftSlot)) + ",xmm0\n");
    compileValue(node->r);
    emit(std::string("\tmovss xmm1,dword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
    switch (node->op) {
    case IR_FADD: emit("\taddss xmm1,xmm0\n"); break;
    case IR_FSUB: emit("\tsubss xmm1,xmm0\n"); break;
    case IR_FMUL: emit("\tmulss xmm1,xmm0\n"); break;
    case IR_FDIV: emit("\tdivss xmm1,xmm0\n"); break;
    default:
        releaseTemp();
        throw Ex("unsupported x64 floating-point arithmetic opcode");
    }
    emit("\tmovss xmm0,xmm1\n");
    releaseTemp();
}

void Codegen_x64::compileFloatUnary(TNode *node) {
    if (!node || !node->l || node->l->valueKind != TVK_FLOAT32)
        throw Ex("x64 floating-point unary operation requires a single-precision operand");
    compileValue(node->l);
    switch (node->op) {
    case IR_FNEG:
        emit("\tmovd eax,xmm0\n\txor eax,-2147483648\n\tmovd xmm0,eax\n");
        return;
    case IR_FABS:
        emit("\tmovd eax,xmm0\n\tand eax,2147483647\n\tmovd xmm0,eax\n");
        return;
    case IR_FPOWTWO:
        emit("\tmulss xmm0,xmm0\n");
        return;
    case IR_FSGN: {
        const std::string negative = makeLabel("fsgn_negative");
        const std::string zero = makeLabel("fsgn_zero");
        const std::string end = makeLabel("fsgn_end");
        emit("\txorps xmm1,xmm1\n\tucomiss xmm0,xmm1\n");
        emit(std::string("\tjp ") + zero + "\n\tje " + zero + "\n\tjb " + negative + "\n");
        emit("\tmov eax,1065353216\n");
        emit(std::string("\tjmp ") + end + "\n");
        emitLabel(negative);
        emit("\tmov eax,-1082130432\n");
        emit(std::string("\tjmp ") + end + "\n");
        emitLabel(zero);
        emit("\txor eax,eax\n");
        emitLabel(end);
        emit("\tmovd xmm0,eax\n");
        return;
    }
    default:
        throw Ex("unsupported x64 floating-point unary opcode");
    }
}

void Codegen_x64::collectCallArguments(TNode *node,
                                       std::vector<TNode*> &arguments,
                                       std::vector<int> &offsets) {
    if (!node) return;
    if (node->op == IR_SEQ) {
        collectCallArguments(node->l, arguments, offsets);
        collectCallArguments(node->r, arguments, offsets);
        return;
    }
    if (node->op != IR_MOVE || !node->l || !node->r || node->r->op != IR_MEM ||
        !node->r->l || node->r->l->op != IR_ARG)
        throw Ex("X64.14 call lowering expected IR_MOVE to IR_MEM(IR_ARG)");

    const int offset = node->r->l->iconst;
    if (offset < 0 || offset % 4 != 0)
        throw Ex("x64 call argument offset is invalid");
    arguments.push_back(node->l);
    offsets.push_back(offset);
}

void Codegen_x64::compileCall(TNode *node, bool floatingReturn) {
    if (!node || !node->l) throw Ex("x64 call is missing its target");
    (void)floatingReturn; // FCALL returns its result in XMM0, as required by Win64.

    std::vector<TNode*> arguments;
    std::vector<int> offsets;
    collectCallArguments(node->r, arguments, offsets);
    if (arguments.size() != offsets.size()) throw Ex("x64 call argument collection failed");

    std::vector<std::size_t> order(arguments.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&offsets](std::size_t a, std::size_t b) {
        return offsets[a] < offsets[b];
    });

    const int expectedCount = node->iconst / 4;
    if (node->iconst < 0 || node->iconst % 4 != 0 || expectedCount != static_cast<int>(arguments.size()))
        throw Ex("x64 call argument count does not match the IR argument frame");
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (offsets[order[i]] != static_cast<int>(i * 4))
            throw Ex("x64 call arguments must occupy contiguous four-byte IR slots");
    }

    const int baseSlot = tempDepth;
    for (std::size_t i = 0; i < arguments.size(); ++i) allocateTemp();

    // Evaluate every argument before setting ABI registers. Nested calls get
    // their own temporary slots above this reserved argument block.
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::size_t argumentIndex = order[i];
        compileValue(arguments[argumentIndex]);
        if (arguments[argumentIndex]->valueKind == TVK_FLOAT32)
            emit(std::string("\tmovss dword ") + memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + ",xmm0\n");
        else
            emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + ",rax\n");
    }

    int targetSlot = -1;
    const bool directTarget = node->l->op == IR_GLOBAL;
    if (!directTarget) {
        targetSlot = allocateTemp();
        compileValue(node->l);
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(targetSlot)) + ",rax\n");
    }

    int outgoingBytes = 32 + (arguments.size() > 4 ? static_cast<int>(arguments.size() - 4) * 8 : 0);
    outgoingBytes = (outgoingBytes + 15) & ~15;
    emit(std::string("\tsub rsp,") + numberText(outgoingBytes) + "\n");

    for (std::size_t i = 0; i < arguments.size() && i < 4; ++i) {
        if (arguments[order[i]]->valueKind == TVK_FLOAT32) {
            emit(std::string("\tmovss ") + parameterXmmRegister(static_cast<int>(i)) + ",dword " +
                 memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + "\n");
        } else {
            const char *reg = parameterRegister(static_cast<int>(i), true);
            emit(std::string("\tmov ") + reg + ",qword " + memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + "\n");
        }
    }
    for (std::size_t i = 4; i < arguments.size(); ++i) {
        const int outgoingOffset = 32 + static_cast<int>(i - 4) * 8;
        if (arguments[order[i]]->valueKind == TVK_FLOAT32) {
            emit(std::string("\tmov eax,dword ") + memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + "\n");
            emit(std::string("\tmov dword [rsp+") + numberText(outgoingOffset) + "],eax\n");
        } else {
            emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(baseSlot + static_cast<int>(i))) + "\n");
            emit(std::string("\tmov qword [rsp+") + numberText(outgoingOffset) + "],rax\n");
        }
    }

    if (directTarget) {
        if (node->l->sconst.empty()) throw Ex("x64 direct call has an empty symbol name");
        emit(std::string("\tcall ") + node->l->sconst + "\n");
    } else {
        emit(std::string("\tmov r10,qword ") + memoryOperand(tempDisplacement(targetSlot)) + "\n");
        emit("\tcall r10\n");
    }
    emit(std::string("\tadd rsp,") + numberText(outgoingBytes) + "\n");

    tempDepth = baseSlot;
}

void Codegen_x64::compileMove(TNode *node) {
    if (!node || !node->l || !node->r || node->r->op != IR_MEM || !node->r->l)
        throw Ex("x64 IR_MOVE destination must be IR_MEM(address)");
    if (node->l->valueKind == TVK_FLOAT32 && node->r->valueKind == TVK_POINTER)
        throw Ex("x64 move cannot store a floating-point value into a pointer slot");

    const int addressSlot = allocateTemp();
    compileAddress(node->r->l);
    emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(addressSlot)) + ",rax\n");
    compileValue(node->l);
    emit(std::string("\tmov r10,qword ") + memoryOperand(tempDisplacement(addressSlot)) + "\n");

    if (node->r->valueKind == TVK_FLOAT32) {
        if (node->l->valueKind == TVK_INT32) emit("\tcvtsi2ss xmm0,eax\n");
        else if (node->l->valueKind != TVK_FLOAT32)
            throw Ex("x64 float stores require a float or integer source");
        emit("\tmovss dword [r10],xmm0\n");
        releaseTemp();
        return;
    }
    if (node->l->valueKind == TVK_FLOAT32) {
        if (node->r->valueKind != TVK_INT32)
            throw Ex("x64 float-to-integer stores require an integer destination");
        emit("\tcvttss2si eax,xmm0\n");
    }

    const bool pointerStore = isPointerKind(node->r->valueKind) || isPointerKind(node->l->valueKind);
    const bool scalarSlotStore = isDirectVariableSlot(node->r->l) &&
                                 node->r->valueKind != TVK_FLOAT32;
    if (pointerStore || scalarSlotStore) emit("\tmov qword [r10],rax\n");
    else emit("\tmov dword [r10],eax\n");
    releaseTemp();
}

void Codegen_x64::compileValue(TNode *node) {
    if (!node) throw Ex("x64 backend received a null expression");

    switch (node->op) {
    case IR_CONST:
        emit(std::string("\tmov eax,") + numberText(node->iconst) + "\n");
        if (node->valueKind == TVK_FLOAT32) emit("\tmovd xmm0,eax\n");
        return;
    case IR_LOCAL: case IR_GLOBAL: case IR_ARG:
        compileAddress(node);
        return;
    case IR_MEM:
        if (!node->l) throw Ex("x64 IR_MEM has no address expression");
        compileAddress(node->l);
        if (node->valueKind == TVK_FLOAT32)
            emit("\tmovss xmm0,dword [rax]\n");
        else if (node->valueKind == TVK_POINTER ||
            (isDirectVariableSlot(node->l) && node->valueKind != TVK_FLOAT32))
            emit("\tmov rax,qword [rax]\n");
        else
            emit("\tmov eax,dword [rax]\n");
        return;
    case IR_CALL:
        compileCall(node, false);
        return;
    case IR_FCALL:
        compileCall(node, true);
        return;
    case IR_JUMPGE: {
        if (!node->l || !node->r || node->sconst.empty())
            throw Ex("x64 checked-index expression is missing an operand or target");
        const int indexSlot = allocateTemp();
        compileValue(node->l);
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(indexSlot)) + ",rax\n");
        compileValue(node->r);
        emit("\tmov ecx,eax\n");
        emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(indexSlot)) + "\n");
        emit("\tcmp eax,ecx\n");
        // Array indexes are 32-bit values. An unsigned comparison also
        // rejects negative indexes, which appear larger than any valid size.
        emit(std::string("\tjae ") + node->sconst + "\n");
        releaseTemp();
        return;
    }
    case IR_JUMPT: case IR_JUMPF:
        if (!node->l || node->sconst.empty())
            throw Ex("x64 checked-branch expression is missing an operand or target");
        compileValue(node->l);
        emit("\ttest rax,rax\n");
        emit(std::string("\t") + (node->op == IR_JUMPT ? "jnz " : "jz ") + node->sconst + "\n");
        return;
    case IR_FCAST:
        compileValue(node->l);
        emit("\tcvtsi2ss xmm0,eax\n");
        return;
    case IR_CAST:
        compileValue(node->l);
        emit("\tcvttss2si eax,xmm0\n");
        return;
    case IR_MOVE:
        compileMove(node);
        return;
    case IR_SEQ:
        // IR_SEQ is explicitly a side-effect-only node in the legacy IR.
        // Execute it once as a statement; its value is intentionally undefined.
        compileStatement(node);
        emit("\txor eax,eax\n");
        return;
    case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIV: case IR_MOD:
    case IR_OR: case IR_XOR:
        compileIntegerBinary(node);
        return;
    case IR_AND: case IR_LOR: {
        if (!node->l || !node->r) throw Ex("x64 logical expression is missing an operand");
        if (node->l->valueKind == TVK_FLOAT32 || node->r->valueKind == TVK_FLOAT32)
            throw Ex("X64.14 logical operation received a floating-point operand");
        const int leftSlot = allocateTemp();
        const std::string endLabel = makeLabel(node->op == IR_AND ? "and_end" : "lor_end");
        compileValue(node->l);
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rax\n");
        emit("\ttest rax,rax\n");
        emit(std::string("\tj") + (node->op == IR_AND ? "z " : "nz ") + endLabel + "\n");
        compileValue(node->r);
        emit("\tmov ecx,eax\n");
        emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
        emit(node->op == IR_AND ? "\tand eax,ecx\n" : "\tor eax,ecx\n");
        emitLabel(endLabel);
        releaseTemp();
        return;
    }
    case IR_SETEQ: case IR_SETNE: case IR_SETLT: case IR_SETGT: case IR_SETLE: case IR_SETGE:
    case IR_FSETEQ: case IR_FSETNE: case IR_FSETLT: case IR_FSETGT: case IR_FSETLE: case IR_FSETGE:
        compileComparison(node);
        return;
    case IR_NEG:
        compileValue(node->l);
        emit("\tneg eax\n");
        return;
    case IR_POWTWO:
        compileValue(node->l);
        emit("\timul eax,eax\n");
        return;
    case IR_ABS: {
        compileValue(node->l);
        const std::string end = makeLabel("abs_end");
        emit("\ttest eax,eax\n");
        emit(std::string("\tjns ") + end + "\n");
        emit("\tneg eax\n");
        emitLabel(end);
        return;
    }
    case IR_FNEG: case IR_FABS: case IR_FSGN: case IR_FPOWTWO:
        compileFloatUnary(node);
        return;
    case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
        compileFloatBinary(node);
        return;
    case IR_SGN: {
        compileValue(node->l);
        const std::string zero = makeLabel("sgn_zero");
        const std::string positive = makeLabel("sgn_positive");
        const std::string end = makeLabel("sgn_end");
        emit("\ttest eax,eax\n");
        emit(std::string("\tjz ") + zero + "\n");
        emit(std::string("\tjns ") + positive + "\n");
        emit("\tmov eax,-1\n");
        emit(std::string("\tjmp ") + end + "\n");
        emitLabel(positive);
        emit("\tmov eax,1\n");
        emit(std::string("\tjmp ") + end + "\n");
        emitLabel(zero);
        emit("\tmov eax,0\n");
        emitLabel(end);
        return;
    }
    case IR_SHL: case IR_SHR: case IR_SAR: {
        const char *instruction = node->op == IR_SHL ? "shl" : (node->op == IR_SHR ? "shr" : "sar");
        if (!node->l || !node->r) throw Ex("x64 shift expression is missing an operand");
        if (node->r->op == IR_CONST) {
            compileValue(node->l);
            emit(std::string("\t") + instruction + " eax," + numberText(node->r->iconst & 31) + "\n");
            return;
        }
        const int leftSlot = allocateTemp();
        compileValue(node->l);
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rax\n");
        compileValue(node->r);
        emit("\tmov ecx,eax\n");
        emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
        emit(std::string("\t") + instruction + " eax,cl\n");
        releaseTemp();
        return;
    }
    default:
        throw Ex(std::string("X64.14 does not yet support expression opcode ") + numberText(node->op));
    }
}

void Codegen_x64::compileStatement(TNode *node) {
    if (!node) return;
    switch (node->op) {
    case IR_SEQ:
        compileStatement(node->l);
        compileStatement(node->r);
        return;
    case IR_MOVE:
        compileMove(node);
        return;
    case IR_CALL:
        compileCall(node, false);
        return;
    case IR_FCALL:
        compileCall(node, true);
        return;
    case IR_JSR: {
        // Blitz JSR/GOSUB labels are internal code regions, not ABI functions.
        // Keep RSP 16-byte aligned while recording the continuation in a
        // 16-byte stack slot. The target returns through the matching IR_RET.
        const std::string returnLabel = makeLabel("jsr_return");
        emit("\tsub rsp,16\n");
        emit(std::string("\tlea rax,[rip+") + returnLabel + "]\n");
        emit("\tmov qword [rsp+8],rax\n");
        emit(std::string("\tjmp ") + node->sconst + "\n");
        emitLabel(returnLabel);
        return;
    }
    case IR_RET:
        emit("\tmov r11,qword [rsp+8]\n");
        emit("\tadd rsp,16\n");
        emit("\tjmp r11\n");
        return;
    case IR_JUMP:
        emit(std::string("\tjmp ") + node->sconst + "\n");
        return;
    case IR_JUMPT: case IR_JUMPF:
        compileValue(node->l);
        emit("\ttest rax,rax\n");
        emit(std::string("\t") + (node->op == IR_JUMPT ? "jnz " : "jz ") + node->sconst + "\n");
        return;
    case IR_JUMPGE: {
        if (!node->l || !node->r) throw Ex("x64 IR_JUMPGE is missing an operand");
        const int leftSlot = allocateTemp();
        compileValue(node->l);
        emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(leftSlot)) + ",rax\n");
        compileValue(node->r);
        emit("\tmov ecx,eax\n");
        emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(leftSlot)) + "\n");
        emit("\tcmp eax,ecx\n");
        emit(std::string("\tjae ") + node->sconst + "\n");
        releaseTemp();
        return;
    }
    case IR_RETURN:
        compileValue(node->l);
        emit(std::string("\tjmp ") + node->sconst + "\n");
        return;
    case IR_RETURN_VOID:
        emit(std::string("\tjmp ") + node->sconst + "\n");
        return;
    case IR_FRETURN:
        if (!node->l) throw Ex("x64 floating-point return is missing its value");
        compileValue(node->l);
        emit(std::string("\tjmp ") + node->sconst + "\n");
        return;
    default:
        compileValue(node);
        return;
    }
}

void Codegen_x64::compileUnsupported(int opcode) const {
    throw Ex(std::string("x64 backend does not support IR opcode ") + numberText(opcode));
}

void Codegen_x64::code(TNode *stmt) {
    if (!inCode) throw Ex("x64 code emitted outside a function");
    try {
        compileStatement(stmt);
    } catch (...) {
        delete stmt;
        throw;
    }
    delete stmt;
}

void Codegen_x64::leave(TNode *cleanup, int popSize) {
    if (!inCode) throw Ex("x64 function leave without matching entry");
    if (popSize < 0 || popSize % 4 != 0) throw Ex("x64 function parameter byte count is invalid");
    if (!parameterKinds.empty() && popSize / 4 != static_cast<int>(parameterKinds.size()))
        throw Ex("x64 function parameter metadata does not match the legacy IR frame size");
    if (parameterKinds.empty() && popSize != 0)
        throw Ex("x64 function is missing parameter type metadata; rebuild compiler IR with X64.14 changes");

    if (cleanup) {
        const int returnValueSlot = allocateTemp();
        const bool floatingReturn = returnKind == TVK_FLOAT32;
        if (floatingReturn)
            emit(std::string("\tmovss dword ") + memoryOperand(tempDisplacement(returnValueSlot)) + ",xmm0\n");
        else
            emit(std::string("\tmov qword ") + memoryOperand(tempDisplacement(returnValueSlot)) + ",rax\n");
        compileStatement(cleanup);
        if (floatingReturn)
            emit(std::string("\tmovss xmm0,dword ") + memoryOperand(tempDisplacement(returnValueSlot)) + "\n");
        else
            emit(std::string("\tmov rax,qword ") + memoryOperand(tempDisplacement(returnValueSlot)) + "\n");
        releaseTemp();
        delete cleanup;
        cleanup = 0;
    }

    const int localBytes = logicalFrameSize * 2;
    const int parameterBytes = static_cast<int>(parameterKinds.size()) * 8;
    int frameBytes = localBytes + parameterBytes + maxTempDepth * 8;
    frameBytes = (frameBytes + 15) & ~15;
    if (frameBytes < 0 || (frameBytes & 15) != 0)
        throw Ex("x64 function stack frame size is invalid");

    out << "\t.align 16\n";
    out << "\t.x64_unwind_begin " << frameBytes << "\n";
    out << functionLabel << "\n";
    out << "\tpush rbp\n";
    out << "\tmov rbp,rsp\n";
    if (frameBytes) out << "\tsub rsp," << frameBytes << "\n";

    // Home each argument from the register associated with its positional slot.
    for (std::size_t i = 0; i < parameterKinds.size(); ++i) {
        const int displacement = parameterDisplacement(static_cast<int>(i));
        const bool floating = parameterKinds[i] == TVK_FLOAT32;
        if (floating && i < 4) {
            out << "\tmovss dword " << memoryOperand(displacement) << ","
                << parameterXmmRegister(static_cast<int>(i)) << "\n";
        } else if (floating) {
            const int incomingOffset = 48 + static_cast<int>(i - 4) * 8;
            out << "\tmovss xmm4,dword [rbp+" << incomingOffset << "]\n";
            out << "\tmovss dword " << memoryOperand(displacement) << ",xmm4\n";
        } else if (i < 4) {
            out << "\tmov qword " << memoryOperand(displacement) << ","
                << parameterRegister(static_cast<int>(i), true) << "\n";
        } else {
            const int incomingOffset = 48 + static_cast<int>(i - 4) * 8;
            out << "\tmov rax,qword [rbp+" << incomingOffset << "]\n";
            out << "\tmov qword " << memoryOperand(displacement) << ",rax\n";
        }
    }

    for (std::size_t i = 0; i < codeFragments.size(); ++i) out << codeFragments[i];
    out << "\tmov rsp,rbp\n";
    out << "\tpop rbp\n";
    out << "\tret\n";
    out << "\t.x64_unwind_end\n";

    codeFragments.clear();
    functionLabel.clear();
    parameterKinds.clear();
    returnKind = TVK_UNKNOWN;
    logicalFrameSize = 0;
    tempDepth = 0;
    maxTempDepth = 0;
    inCode = false;
}

void Codegen_x64::label(const std::string &value) {
    if (inCode) emitLabel(value);
    else dataFragments.push_back(value + "\n");
}

void Codegen_x64::i_data(int value, const std::string &labelValue) {
    if (!labelValue.empty()) dataFragments.push_back(labelValue + "\n");
    dataFragments.push_back(std::string("\t.dd ") + numberText(value) + "\n");
}

void Codegen_x64::s_data(const std::string &value, const std::string &labelValue) {
    if (!labelValue.empty()) dataFragments.push_back(labelValue + "\n");
    if (value.empty()) {
        dataFragments.push_back("\t.db 0\n");
        return;
    }
    std::ostringstream bytes;
    bytes << "\t.db ";
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (i) bytes << ",";
        bytes << static_cast<unsigned int>(static_cast<unsigned char>(value[i]));
    }
    bytes << ",0\n";
    dataFragments.push_back(bytes.str());
}

void Codegen_x64::p_data(const std::string &value, const std::string &labelValue) {
    if (!labelValue.empty()) dataFragments.push_back(labelValue + "\n");
    if (value.empty()) throw Ex("x64 pointer data value is empty");
    // Numeric values are emitted directly; symbolic values become ABS64
    // relocations in the x64 assembler and are fixed by the linker/loader.
    dataFragments.push_back(std::string("\t.dq ") + value + "\n");
}

void Codegen_x64::align_data(int alignment) {
    if (alignment <= 0 || alignment > 4096 || (alignment & (alignment - 1)) != 0)
        throw Ex("x64 data alignment must be a power of two between 1 and 4096");
    dataFragments.push_back(std::string("\t.align ") + numberText(alignment) + "\n");
}

void Codegen_x64::flush() {
    for (std::size_t i = 0; i < dataFragments.size(); ++i) out << dataFragments[i];
    dataFragments.clear();
}
