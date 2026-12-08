#ifndef CODEGEN_X64_H
#define CODEGEN_X64_H

#include "../codegen.h"

class Codegen_x64 : public Codegen {
public:
    Codegen_x64(std::ostream &out, bool debug);

    virtual void enter(const std::string &label, int frameSize);
    virtual void code(TNode *code);
    virtual void leave(TNode *cleanup, int popSize);
    virtual void label(const std::string &label);
    virtual void i_data(int value, const std::string &label = "");
    virtual void s_data(const std::string &value, const std::string &label = "");
    virtual void p_data(const std::string &value, const std::string &label = "");
    virtual void align_data(int alignment);
    virtual void flush();

private:
    void notImplemented() const;
};

#endif
