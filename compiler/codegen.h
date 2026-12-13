#ifndef CODEGEN_H
#define CODEGEN_H

#include "std.h"

enum{
	IR_JUMP,IR_JUMPT,IR_JUMPF,IR_JUMPGE,

	IR_SEQ,IR_MOVE,IR_MEM,IR_LOCAL,IR_GLOBAL,IR_ARG,IR_CONST,

	IR_JSR,IR_RET,IR_AND,IR_OR,IR_LOR,IR_XOR,IR_SHL,IR_SHR,IR_SAR,

	IR_CALL,IR_RETURN,IR_CAST,
	IR_NEG,IR_ADD,IR_SUB,IR_MUL,IR_DIV,IR_MOD,IR_ABS,IR_SGN,IR_POWTWO,
	IR_SETEQ,IR_SETNE,IR_SETLT,IR_SETGT,IR_SETLE,IR_SETGE,

	IR_FCALL,IR_FRETURN,IR_FCAST,
	IR_FNEG,IR_FADD,IR_FSUB,IR_FMUL,IR_FDIV,IR_FABS,IR_FSGN,IR_FPOWTWO,
	IR_FSETEQ,IR_FSETNE,IR_FSETLT,IR_FSETGT,IR_FSETLE,IR_FSETGE,

	// x64-only explicit return from a void Blitz function. IR_RET remains the
	// lightweight return used by the main-program JSR/GOSUB subroutine path.
	IR_RETURN_VOID,
};

// The original IR used 32-bit values for everything. The x64 backend needs
// enough information to distinguish a scalar, an IEEE-754 single, a pointer,
// and an address being used to reach a value.
enum TNodeValueKind {
	TVK_UNKNOWN,
	TVK_INT32,
	TVK_FLOAT32,
	TVK_POINTER,
	TVK_ADDRESS
};

struct TNode{

	int op;				//opcode
	TNode *l,*r;		//args
	int iconst;			//for CONST type_int
	string sconst;		//for CONST type_string
	TNodeValueKind valueKind;

	static TNodeValueKind defaultValueKind(int op, TNode *l, TNode *r) {
		switch (op) {
		case IR_LOCAL: case IR_GLOBAL: case IR_ARG:
			return TVK_ADDRESS;
		case IR_FCALL: case IR_FRETURN: case IR_FCAST:
		case IR_FNEG: case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
		case IR_FABS: case IR_FSGN: case IR_FPOWTWO:
			return TVK_FLOAT32;
		case IR_FSETEQ: case IR_FSETNE: case IR_FSETLT:
		case IR_FSETGT: case IR_FSETLE: case IR_FSETGE:
			return TVK_INT32;
		case IR_ADD:
			if (l && (l->valueKind == TVK_ADDRESS || l->valueKind == TVK_POINTER)) return TVK_ADDRESS;
			if (r && (r->valueKind == TVK_ADDRESS || r->valueKind == TVK_POINTER)) return TVK_ADDRESS;
			return TVK_INT32;
		case IR_JUMPT: case IR_JUMPF:
			// These nodes test a value and branch while leaving it in RAX. Keep
			// its type so debug null checks do not turn pointer arithmetic into
			// 32-bit integer arithmetic on x64.
			return l ? l->valueKind : TVK_UNKNOWN;
		case IR_CONST: case IR_AND: case IR_OR: case IR_LOR: case IR_XOR:
		case IR_SHL: case IR_SHR: case IR_SAR: case IR_NEG: case IR_SUB:
		case IR_MUL: case IR_DIV: case IR_MOD: case IR_ABS: case IR_SGN:
		case IR_POWTWO: case IR_SETEQ: case IR_SETNE: case IR_SETLT:
		case IR_SETGT: case IR_SETLE: case IR_SETGE:
		case IR_CAST:
			return TVK_INT32;
		case IR_SEQ:
			return r ? r->valueKind : (l ? l->valueKind : TVK_UNKNOWN);
		case IR_MOVE:
			return l ? l->valueKind : TVK_UNKNOWN;
		default:
			return TVK_UNKNOWN;
		}
	}

	TNode( int op,TNode *l=0,TNode *r=0 )
		:op(op),l(l),r(r),iconst(0),valueKind(defaultValueKind(op,l,r)){}
	TNode( int op,TNode *l,TNode *r,int i )
		:op(op),l(l),r(r),iconst(i),valueKind(defaultValueKind(op,l,r)){}
	TNode( int op,TNode *l,TNode *r,const string &s )
		:op(op),l(l),r(r),iconst(0),sconst(s),valueKind(defaultValueKind(op,l,r)){}
	~TNode(){ delete l;delete r; }

	void log();
};

class Codegen{
public:
	ostream &out;
	bool debug;
	Codegen( ostream &out,bool debug ):out( out ),debug( debug ){}

	virtual void enter( const string &l,int frameSize )=0;
	// Optional typed entry point. Existing backends keep their original ABI;
	// x64 uses the parameter kinds to home the Windows x64 argument registers.
	virtual void enter( const string &l,int frameSize,const vector<TNodeValueKind> &paramKinds ) {
		(void)paramKinds;
		enter(l,frameSize);
	}
	virtual void enter( const string &l,int frameSize,const vector<TNodeValueKind> &paramKinds,
		TNodeValueKind returnKind ) {
		(void)returnKind;
		enter(l,frameSize,paramKinds);
	}
	virtual void code( TNode *code )=0;
	virtual void leave( TNode *cleanup,int pop_sz )=0;
	virtual void label( const string &l )=0;
	virtual void i_data( int i,const string &l="" )=0;
	virtual void s_data( const string &s,const string &l="" )=0;
	virtual void p_data( const string &p,const string &l="" )=0;
	virtual void align_data( int n )=0;
	virtual void flush()=0;
};

#endif
