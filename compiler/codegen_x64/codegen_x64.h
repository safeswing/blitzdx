#ifndef CODEGEN_X64_H
#define CODEGEN_X64_H

#include "../codegen.h"

class Codegen_x64 : public Codegen {
public:
    Codegen_x64(std::ostream &out, bool debug);

    virtual void enter(const std::string &label, int frameSize);
    virtual void enter(const std::string &label, int frameSize,
                       const std::vector<TNodeValueKind> &paramKinds);
    virtual void enter(const std::string &label, int frameSize,
                       const std::vector<TNodeValueKind> &paramKinds,
                       TNodeValueKind returnKind);
    virtual void code(TNode *code);
    virtual void leave(TNode *cleanup, int popSize);
    virtual void label(const std::string &label);
    virtual void i_data(int value, const std::string &label = "");
    virtual void s_data(const std::string &value, const std::string &label = "");
    virtual void p_data(const std::string &value, const std::string &label = "");
    virtual void align_data(int alignment);
    virtual void flush();

private:
    bool inCode;
    std::string functionLabel;
    int logicalFrameSize;
    int tempDepth;
    int maxTempDepth;
    unsigned int labelCounter;
    std::vector<TNodeValueKind> parameterKinds;
    TNodeValueKind returnKind;
    std::vector<std::string> codeFragments;
    std::vector<std::string> dataFragments;

    void emit(const std::string &text);
    void emitLabel(const std::string &text);
    std::string makeLabel(const char *prefix);
    int allocateTemp();
    void releaseTemp();
    int localDisplacement(int logicalOffset) const;
    int parameterDisplacement(int parameterIndex) const;
    int tempDisplacement(int slot) const;

    void compileStatement(TNode *node);
    void compileValue(TNode *node);
    void compileMove(TNode *node);
    void compileCall(TNode *node, bool floatingReturn);
    void collectCallArguments(TNode *node, std::vector<TNode*> &arguments,
                              std::vector<int> &offsets);
    void compileComparison(TNode *node);
    void compileFloatComparison(TNode *node);
    void compileFloatBinary(TNode *node);
    void compileFloatUnary(TNode *node);
    void compileIntegerBinary(TNode *node);
    void compileAddress(TNode *node);
    void compileUnsupported(int opcode) const;
    std::string memoryOperand(int displacement, const char *base = "rbp") const;
};

#endif
