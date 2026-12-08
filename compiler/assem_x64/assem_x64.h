#ifndef ASSEM_X64_H
#define ASSEM_X64_H

#include "../assem.h"

class Assem_x64 : public Assem {
public:
    Assem_x64(std::istream &in, Module *mod);
    virtual void assemble();
};

#endif
