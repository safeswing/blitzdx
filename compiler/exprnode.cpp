
#include "std.h"
#include "nodes.h"

#include <math.h>
#include <float.h>
#include <sstream>
#ifdef _M_X64
#include <xmmintrin.h>
#endif

//////////////////////////////////
// Cast an expression to a type //
//////////////////////////////////
ExprNode *ExprNode::castTo( Type *ty,Environ *e ){
	if( !sem_type->canCastTo( ty ) ){
		ex("Illegal type conversion (" + sem_type->name() + " -> " + ty->name() + ")");
	}

	ExprNode *cast=d_new CastNode( this,ty );
	return cast->semant( e );
}

ExprNode *CastNode::semant( Environ *e ){
	if( !expr->sem_type ){
		expr=expr->semant( e );
	}

	if( ConstNode *c=expr->constNode() ){
		ExprNode *e;
		if( type==Type::int_type ) e=d_new IntConstNode( c->intValue() );
		else if( type==Type::float_type ) e=d_new FloatConstNode( c->floatValue() );
		else if (type->structType() || type->listType()) e = d_new NullConstNode();
		else e=d_new StringConstNode( c->stringValue() );
		delete this;
		return e;
	}

	sem_type=type;
	return this;
}

//////////////////////////////////
// Cast an expression to a type //
//////////////////////////////////
TNode *CastNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
#ifdef BLITZ_TARGET_X64
	if( sem_type==Type::native_pointer_type || expr->sem_type==Type::native_pointer_type ){
		// Blitz % values commonly store opaque entity and resource handles. On
		// x64, keep their full pointer width when crossing between % and @ APIs.
		t->valueKind=TVK_POINTER;
		return t;
	}
#endif
	if( expr->sem_type==Type::float_type && sem_type==Type::int_type ){
		//float->int
		return d_new TNode( IR_CAST,t,0 );
	}
	if( expr->sem_type==Type::int_type && sem_type==Type::float_type ){
		//int->float
		return d_new TNode( IR_FCAST,t,0 );
	}
	if( expr->sem_type==Type::string_type && sem_type==Type::int_type ){
		//str->int
		TNode *value=call( "__bbStrToInt",t );
		value->valueKind=TVK_INT32;
		return value;
	}
	if( expr->sem_type==Type::int_type && sem_type==Type::string_type ){
		//int->str
		TNode *value=call( "__bbStrFromInt",t );
		value->valueKind=TVK_POINTER;
		return value;
	}
	if( expr->sem_type==Type::string_type && sem_type==Type::float_type ){
		//str->float
		return fcall( "__bbStrToFloat",t );
	}
	if( expr->sem_type==Type::float_type && sem_type==Type::string_type ){
		//float->str
		TNode *value=call( "__bbStrFromFloat",t );
		value->valueKind=TVK_POINTER;
		return value;
	}
	if( expr->sem_type->structType() && sem_type==Type::string_type ){
		//obj->str
		TNode *value=call( "__bbObjToStr",t );
		value->valueKind=TVK_POINTER;
		return value;
	}
	return t;
}

/////////////////////////////
// Sequence of Expressions //
/////////////////////////////
void ExprSeqNode::semant( Environ *e ){
	for( int k=0;k<exprs.size();++k ){
		if( exprs[k] ) exprs[k]=exprs[k]->semant( e );
	}
}

TNode *ExprSeqNode::translate( Codegen *g,bool cfunc ){
	TNode *t=0,*l=0;
	for( int k=0;k<exprs.size();++k ){

		TNode *q=exprs[k]->translate(g);

		if( cfunc ){
			Type *ty=exprs[k]->sem_type;
			if( ty->stringType() ){
				q=call( "__bbStrToCStr",q );
				q->valueKind=TVK_POINTER;
			}else if( ty->structType() ){
				q=d_new TNode( IR_MEM,q );
				q->valueKind=TVK_POINTER;
			}else if( ty==Type::void_type ){
				q=d_new TNode( IR_MEM,add(q,iconst(4)) );
				q->valueKind=TVK_POINTER;
			}
		}

		TNode *p;
		p=d_new TNode( IR_ARG,0,0,k*4 );
		p=d_new TNode( IR_MEM,p,0 );
		p=d_new TNode( IR_MOVE,q,p );
		p=d_new TNode( IR_SEQ,p,0 );
		if( l ) l->r=p;
		else t=p;
		l=p;
	}
	return t;
}

void ExprSeqNode::castTo( DeclSeq *decls,Environ *e,bool cfunc ){
	if( exprs.size()>decls->size() ) ex( "Too many parameters" );
	for( int k=0;k<decls->size();++k ){
		Decl *d=decls->decls[k];
		if( k<exprs.size() && exprs[k] ){

			if( cfunc && d->type->structType() ){
				if( exprs[k]->sem_type->structType() ){
				}else if( exprs[k]->sem_type->intType() ){
					exprs[k]->sem_type=Type::void_type;
				}else{
					ex("Illegal type conversion (" + exprs[k]->sem_type->name() + " -> " + d->type->name() + ")");
				}
				continue;
			}

			exprs[k]=exprs[k]->castTo( d->type,e );

		}else{
			if( !d->defType ) ex( "Not enough parameters" );
			ExprNode *expr=constValue( d->defType );
			if( k<exprs.size() ) exprs[k]=expr;
			else exprs.push_back( expr );
		}
	}
}

void ExprSeqNode::castTo( Type *t,Environ *e ){
	for( int k=0;k<exprs.size();++k ){
		exprs[k]=exprs[k]->castTo( t,e );
	}
}

///////////////////
// Function call //
///////////////////
ExprNode *CallNode::semant( Environ *e ){
	Type *t=e->findType( tag );
	sem_decl=e->findFunc( ident );
	if( !sem_decl || !(sem_decl->kind & DECL_FUNC) ) ex( "Function '"+ident+"' not found" );
	FuncType *f=sem_decl->type->funcType();
	if( t && f->returnType!=t ) ex( "incorrect function return type" );
	exprs->semant( e );
	exprs->castTo( f->params,e,f->cfunc );
	sem_type=f->returnType;
	return this;
}

TNode *CallNode::translate( Codegen *g ){

	FuncType *f=sem_decl->type->funcType();

	TNode *t;
	TNode *l=global( "_f"+ident );
	TNode *r=exprs->translate( g,f->cfunc );

	if( f->userlib ){
		l=d_new TNode( IR_MEM,l );
		l->valueKind=TVK_POINTER;
		usedfuncs.insert( ident );
	}

	if( sem_type==Type::float_type ){
		t=d_new TNode( IR_FCALL,l,r,exprs->size()*4 );
	}else{
		t=d_new TNode( IR_CALL,l,r,exprs->size()*4 );
	}
	if( sem_type==Type::float_type ) t->valueKind=TVK_FLOAT32;
	else if( sem_type==Type::string_type || sem_type==Type::null_type || sem_type==Type::native_pointer_type ||
		sem_type->structType() || sem_type->vectorType() || sem_type->listType() ) t->valueKind=TVK_POINTER;
	else t->valueKind=TVK_INT32;

	if( f->returnType->stringType() ){
		if( f->cfunc ){
			t=call( "__bbCStrToStr",t );
			t->valueKind=TVK_POINTER;
		}
	}
	return t;
}

/////////////////////////
// Variable expression //
/////////////////////////
ExprNode *VarExprNode::semant( Environ *e ){
	var->semant( e );
	sem_type=var->sem_type;
	ConstType *c=sem_type->constType();
	if( !c ) return this;
	ExprNode *expr=constValue( c );
	delete this;return expr;
}

TNode *VarExprNode::translate( Codegen *g ){
	return var->load( g );
}

//////////////////////
// Integer constant //
//////////////////////
IntConstNode::IntConstNode( int n ):value(n){
	sem_type=Type::int_type;
}

TNode *IntConstNode::translate( Codegen *g ){
	return d_new TNode( IR_CONST,0,0,value );
}

int IntConstNode::intValue(){
	return value;
}

float IntConstNode::floatValue(){
	return value;
}

string IntConstNode::stringValue(){
	return itoa( value );
}

///////////////////
// Null constant //
///////////////////
NullConstNode::NullConstNode() {
	sem_type = Type::null_type;
}

TNode* NullConstNode::translate(Codegen* g) {
	TNode *value=d_new TNode(IR_CONST, 0, 0, 0);
	value->valueKind=TVK_POINTER;
	return value;
}

int NullConstNode::intValue() {
	ex("Can't convert null to int");
	return 0;
}

float NullConstNode::floatValue() {
	ex("Can't convert null to float");
	return 0.f;
}

string NullConstNode::stringValue() {
	ex("Can't convert null to string");
	return string("");
}

////////////////////
// Float constant //
////////////////////
FloatConstNode::FloatConstNode( float f ):value(f){
	sem_type=Type::float_type;
}

TNode *FloatConstNode::translate( Codegen *g ){
	TNode *valueNode=d_new TNode( IR_CONST,0,0,*(int*)&value );
	valueNode->valueKind=TVK_FLOAT32;
	return valueNode;
}

int FloatConstNode::intValue(){
	float flt=value;
	int temp;
#ifdef _M_IX86
	_control87( _RC_NEAR|_PC_24|_EM_INVALID|_EM_ZERODIVIDE|_EM_OVERFLOW|_EM_UNDERFLOW|_EM_INEXACT|_EM_DENORMAL,0xfffff );
	_asm{
		fld [flt];
		fistp [temp];
	}
	_control87( _CW_DEFAULT,0xfffff );
#elif defined(_M_X64)
	const unsigned int savedMxcsr = _mm_getcsr();
	const unsigned int nearestMxcsr = (savedMxcsr & ~_MM_ROUND_MASK) | _MM_ROUND_NEAREST;
	_mm_setcsr(nearestMxcsr);
	temp = _mm_cvtss_si32(_mm_set_ss(flt));
	_mm_setcsr(savedMxcsr);
#else
	temp = static_cast<int>(nearbyintf(flt));
#endif
	return temp;
}

float FloatConstNode::floatValue(){
	return value;
}

string FloatConstNode::stringValue(){
	return ftoa( value );
}

/////////////////////
// String constant //
/////////////////////
StringConstNode::StringConstNode( const string &s ):value(s){
	sem_type=Type::string_type;
}

TNode *StringConstNode::translate( Codegen *g ){
	string lab=genLabel();
	g->s_data( value,lab );
	TNode *valueNode=call( "__bbStrConst",global( lab ) );
	valueNode->valueKind=TVK_POINTER;
	return valueNode;
}

int StringConstNode::intValue(){
	return atoi( value );
}

float StringConstNode::floatValue(){
	return (float)atof( value );
}

string StringConstNode::stringValue(){
	return value;
}

////////////////////
// Unary operator //
////////////////////
ExprNode *UniExprNode::semant( Environ *e ){
	expr=expr->semant( e );
	sem_type=expr->sem_type;
	if( sem_type!=Type::int_type && sem_type!=Type::float_type ) ex( "Illegal operator for type" );
	if( ConstNode *c=expr->constNode() ){
		ExprNode *e;
		if( sem_type==Type::int_type ){
			switch( op ){
			case '+':e=d_new IntConstNode( +c->intValue() );break;
			case '-':e=d_new IntConstNode( -c->intValue() );break;
			case ABS:e=d_new IntConstNode( abs(c->intValue()) );break;
			case SGN:e=d_new IntConstNode( c->intValue()>0 ? 1 : (c->intValue()<0 ? -1 : 0) );break;
			case POWTWO:e = d_new IntConstNode(c->intValue() * c->intValue()); break;
			}
		}else{
			switch( op ){
			case '+':e=d_new FloatConstNode( +c->floatValue() );break;
			case '-':e=d_new FloatConstNode( -c->floatValue() );break;
			case ABS:e=d_new FloatConstNode( abs(c->floatValue()) );break;
			case SGN:e=d_new FloatConstNode( c->floatValue()>0 ? 1 : (c->floatValue()<0 ? -1 : 0) );break;
			case POWTWO:e = d_new FloatConstNode(c->floatValue() * c->floatValue());break;
			}
		}
		delete this;
		return e;
	}
	return this;
}

TNode *UniExprNode::translate( Codegen *g ){
	int n=0;
	TNode *l=expr->translate( g );
	if( sem_type==Type::int_type ){
		switch( op ){
		case '+':return l;
		case '-':n = IR_NEG;break;
		case ABS:n = IR_ABS; break;
		case SGN:n = IR_SGN; break;
		case POWTWO:n = IR_POWTWO;
		}
	}else{
		switch( op ){
		case '+':return l;
		case '-':n = IR_FNEG;break;
		case ABS:n = IR_FABS; break;
		case SGN:n = IR_FSGN; break;
		case POWTWO:n = IR_FPOWTWO;
		}
	}
	return d_new TNode( n,l,0 );
}

/////////////////////////////////////////////////////
// boolean expression - accepts ints, returns ints //
/////////////////////////////////////////////////////
ExprNode* BinExprNode::semant(Environ* e) {
	lhs = lhs->semant(e); lhs = lhs->castTo(Type::int_type, e);
	rhs = rhs->semant(e); rhs = rhs->castTo(Type::int_type, e);
	ConstNode* lc = lhs->constNode(), * rc;
	if (lc) {
		switch (op) {
		case AND:
			if (lc->intValue()) { //Only evaluate right expression, if left expression is not false
				rc = rhs->constNode();
				if (rc) {
					ExprNode* expr;
					expr = d_new IntConstNode(lc->intValue() & rc->intValue());
					delete this;
					return expr;
				}
			}
			else { //If left expression is false, the whole expression must be false
				ExprNode* expr;
				expr = d_new IntConstNode(lc->intValue());
				delete this;
				return expr;
			}
			break;
		case OR:
			//Short-circuit evaluation cannot be applied to bitwise OR;
			//implement logical OR with another keyword
			//It is done ~ Salvage
			rc = rhs->constNode();
			if (rc) {
				ExprNode* expr;
				expr = d_new IntConstNode(lc->intValue() | rc->intValue());
				delete this;
				return expr;
			}
			break;
		case LOR:
			if (lc->intValue()) { //Only evaluate right expression, if left expression is false
				rc = rhs->constNode();
				if (rc) {
					ExprNode* expr;
					expr = d_new IntConstNode(lc->intValue() || rc->intValue());
					delete this;
					return expr;
				}
			}
			else { //If left expression is true, the whole expression must be true
				ExprNode* expr;
				expr = d_new IntConstNode(1);
				delete this;
				return expr;
			}
			break;
		case XOR:
			rc = rhs->constNode();
			if (rc) {
				ExprNode* expr;
				expr = d_new IntConstNode(lc->intValue() ^ rc->intValue());
				delete this;
				return expr;
			}
			break;
		case SHL:
			rc = rhs->constNode();
			if (rc) {
				ExprNode* expr;
				expr = d_new IntConstNode(lc->intValue() << rc->intValue());
				delete this;
				return expr;
			}
			break;
		case SHR:
			rc = rhs->constNode();
			if (rc) {
				ExprNode* expr;
				expr = d_new IntConstNode((unsigned)lc->intValue() >> rc->intValue());
				delete this;
				return expr;
			}
			break;
		case SAR:
			rc = rhs->constNode();
			if (rc) {
				ExprNode* expr;
				expr = d_new IntConstNode(lc->intValue() >> rc->intValue());
				delete this;
				return expr;
			}
			break;
		}
	}
	sem_type=Type::int_type;
	return this;
}

TNode *BinExprNode::translate( Codegen *g ){
	TNode *l=lhs->translate( g );
	TNode *r=rhs->translate( g );
	int n = 0; std::string label;
	switch( op ){
	case AND:n = IR_AND; label = genLabel(); break;
	case LOR:n = IR_LOR; label = genLabel(); break;
	case OR:n = IR_OR; break; case XOR:n = IR_XOR; break;
	case SHL:n = IR_SHL; break; case SHR:n = IR_SHR; break; case SAR:n = IR_SAR;break;
	}
	return d_new TNode(n, l, r, label);
}

///////////////////////////
// arithmetic expression //
///////////////////////////
ExprNode *ArithExprNode::semant( Environ *e ){
	lhs=lhs->semant(e);
	rhs=rhs->semant(e);
	if( lhs->sem_type->structType() || rhs->sem_type->structType() ||
		lhs->sem_type->listType() || rhs->sem_type->listType() ){
		ex( "Arithmetic operator cannot be applied to custom type objects" );
	}
	if( lhs->sem_type==Type::string_type || rhs->sem_type==Type::string_type ){
		//one side is a string - only + operator...
		if( op!='+' ) ex( "Operator cannot be applied to strings" );
		sem_type=Type::string_type;
	}else if( op=='^' || lhs->sem_type==Type::float_type || rhs->sem_type==Type::float_type ){
		//It's ^, or one side is a float
		sem_type=Type::float_type;
	}else{
		//must be 2 ints
		sem_type=Type::int_type;
	}
	lhs=lhs->castTo( sem_type,e );
	rhs=rhs->castTo( sem_type,e );
	ConstNode *lc=lhs->constNode(),*rc=rhs->constNode();
	if( rc && (op=='/' || op==MOD) ){
		if( (sem_type==Type::int_type && !rc->intValue()) || (sem_type==Type::float_type && !rc->floatValue()) ){
			ex( "Division by zero" );
		}
	}
	if( lc && rc ){
		ExprNode *expr;
		if( sem_type==Type::string_type ){
			expr=d_new StringConstNode( lc->stringValue()+rc->stringValue() );
		}else if( sem_type==Type::int_type ){
			switch( op ){
			case '+':expr=d_new IntConstNode( lc->intValue()+rc->intValue() );break;
			case '-':expr=d_new IntConstNode( lc->intValue()-rc->intValue() );break;
			case '*':expr=d_new IntConstNode( lc->intValue()*rc->intValue() );break;
			case '/':expr=d_new IntConstNode( lc->intValue()/rc->intValue() );break;
			case MOD:expr=d_new IntConstNode( lc->intValue()%rc->intValue() );break;
			}
		}else{
			switch( op ){
			case '+':expr=d_new FloatConstNode( lc->floatValue()+rc->floatValue() );break;
			case '-':expr=d_new FloatConstNode( lc->floatValue()-rc->floatValue() );break;
			case '*':expr=d_new FloatConstNode( lc->floatValue()*rc->floatValue() );break;
			case '/':expr=d_new FloatConstNode( lc->floatValue()/rc->floatValue() );break;
			case MOD:expr=d_new FloatConstNode( fmod( lc->floatValue(),rc->floatValue() ) );break;
			case '^':expr=d_new FloatConstNode( pow( lc->floatValue(),rc->floatValue() ) );break;
			}
		}
		delete this;
		return expr;
	}
	return this;
}

TNode *ArithExprNode::translate( Codegen *g ){
	TNode *l=lhs->translate( g );
	TNode *r=rhs->translate( g );
	if( sem_type==Type::string_type ){
		TNode *value=call( "__bbStrConcat",l,r );
		value->valueKind=TVK_POINTER;
		return value;
	}
	int n=0;
	if( sem_type==Type::int_type ){
		switch( op ){
		case '+':n=IR_ADD;break;case '-':n=IR_SUB;break;
		case '*':n=IR_MUL;break;case '/':n=IR_DIV;break;
		case MOD:n=IR_MOD;break;
		}
	}else{
		switch( op ){
		case '+':n=IR_FADD;break;case '-':n=IR_FSUB;break;
		case '*':n=IR_FMUL;break;case '/':n=IR_FDIV;break;
		case MOD:return fcall("__bbFMod", l, r);
		case '^':return fcall( "__bbFPow",l,r );
		}
	}
	return d_new TNode( n,l,r );
}

/////////////////////////
// relation expression //
/////////////////////////
ExprNode *RelExprNode::semant( Environ *e ){
	lhs=lhs->semant(e);
	rhs=rhs->semant(e);
	if( lhs->sem_type->structType() || rhs->sem_type->structType() ||
		lhs->sem_type->listType() || rhs->sem_type->listType() ){
		if( op!='=' && op!=NE ) ex( "Illegal operator for custom type objects" );
		opType=lhs->sem_type!=Type::null_type ? lhs->sem_type : rhs->sem_type;
	}else if( lhs->sem_type==Type::string_type || rhs->sem_type==Type::string_type ){
		opType=Type::string_type;
	}else if( lhs->sem_type==Type::float_type || rhs->sem_type==Type::float_type ){
		opType=Type::float_type;
	}else{
		opType=Type::int_type;
	}
	sem_type=Type::int_type;
	lhs=lhs->castTo( opType,e );
	rhs=rhs->castTo( opType,e );
	ConstNode *lc=lhs->constNode(),*rc=rhs->constNode();
	if( lc && rc ){
		ExprNode *expr;
		if( opType==Type::string_type ){
			switch( op ){
			case '<':expr=d_new IntConstNode( lc->stringValue()< rc->stringValue() );break;
			case '=':expr=d_new IntConstNode( lc->stringValue()==rc->stringValue() );break;
			case '>':expr=d_new IntConstNode( lc->stringValue()> rc->stringValue() );break;
			case LE: expr=d_new IntConstNode( lc->stringValue()<=rc->stringValue() );break;
			case NE: expr=d_new IntConstNode( lc->stringValue()!=rc->stringValue() );break;
			case GE: expr=d_new IntConstNode( lc->stringValue()>=rc->stringValue() );break;
			}
		}else if( opType==Type::float_type ){
			switch( op ){
			case '<':expr=d_new IntConstNode( lc->floatValue()< rc->floatValue() );break;
			case '=':expr=d_new IntConstNode( lc->floatValue()==rc->floatValue() );break;
			case '>':expr=d_new IntConstNode( lc->floatValue()> rc->floatValue() );break;
			case LE: expr=d_new IntConstNode( lc->floatValue()<=rc->floatValue() );break;
			case NE: expr=d_new IntConstNode( lc->floatValue()!=rc->floatValue() );break;
			case GE: expr=d_new IntConstNode( lc->floatValue()>=rc->floatValue() );break;
			}
		}else{
			switch( op ){
			case '<':expr=d_new IntConstNode( lc->intValue()< rc->intValue() );break;
			case '=':expr=d_new IntConstNode( lc->intValue()==rc->intValue() );break;
			case '>':expr=d_new IntConstNode( lc->intValue()> rc->intValue() );break;
			case LE: expr=d_new IntConstNode( lc->intValue()<=rc->intValue() );break;
			case NE: expr=d_new IntConstNode( lc->intValue()!=rc->intValue() );break;
			case GE: expr=d_new IntConstNode( lc->intValue()>=rc->intValue() );break;
			}
		}
		delete this;
		return expr;
	}
	return this;
}

TNode *RelExprNode::translate( Codegen *g ){
	TNode *l=lhs->translate( g );
	TNode *r=rhs->translate( g );
	return compare( op,l,r,opType );
}

////////////////////
// New expression //
////////////////////
ExprNode *NewNode::semant( Environ *e ){
	if( ident=="list" ){
		if( elementIdent.empty() ) ex( "List<T> requires an element type" );
		Type *element=e->findType( elementIdent );
		if( !element || element==Type::null_type || element->listType() ||
			(element!=Type::int_type && element!=Type::float_type && element!=Type::string_type &&
			!element->structType()) ) ex( "List<T> element type is not supported" );
		Environ *owner=e;
		while( owner->globals ) owner=owner->globals;
		ListType *listType=0;
		for( int k=0;k<owner->types.size();++k ){
			ListType *candidate=owner->types[k]->listType();
			if( candidate && candidate->elementType==element ){ listType=candidate;break; }
		}
		if( !listType ){
			listType=d_new ListType( element );
			owner->types.push_back( listType );
		}
		if( args && args->size() ) ex( "List<T> constructor takes no parameters" );
		sem_type=listType;
		return this;
	}
	sem_type=e->findType( ident );
	if( !sem_type ) ex( "custom type name not found" );
	if( sem_type->structType()==0 ) ex( "type is not a custom type" );
	if(args) args->semant(e);
	Decl *constructor=e->findFunc(ident+"_New");
	StructType *structType=sem_type->structType();
	bool hasFieldDefaults=false;
	for( int k=0;k<structType->fields->size();++k ){
		if( structType->fields->decls[k]->defType ) hasFieldDefaults=true;
	}
	if((args && args->size()) && !constructor) ex("Constructor '"+ident+"_New' not found");
	if(constructor || hasFieldDefaults){
		static unsigned int nextTemporary=0;
		ostringstream tempName;tempName<<"__construct_"<<nextTemporary++;
		tempDecl=e->decls->insertDecl(tempName.str(),sem_type,DECL_LOCAL);
		if(constructor){
			a_ptr<ExprSeqNode> callArgs(d_new ExprSeqNode());
			DeclVarNode *selfVar=d_new DeclVarNode(tempDecl);
			callArgs->push_back(d_new VarExprNode(selfVar));
			if(args) for(int i=0;i<args->size();++i){ callArgs->push_back(args->exprs[i]);args->exprs[i]=0; }
			delete args;args=0;
			constructorCall=d_new CallNode(ident+"_New","",callArgs.release());
			constructorCall=static_cast<CallNode*>(constructorCall->semant(e));
		}
	}
	return this;
}

TNode *NewNode::translate( Codegen *g ){
	if( ListType *list=sem_type->listType() ){
		Type *element=list->elementType;
		string desc;
		if( element==Type::int_type ) desc="__bbIntType";
		else if( element==Type::float_type ) desc="__bbFltType";
		else if( element==Type::string_type ) desc="__bbStrType";
		else if( StructType *s=element->structType() ) desc="_t"+s->ident;
		else ex( "List<T> element type is not supported" );
		TNode *value=call( "__bbListNew",global(desc) );
		value->valueKind=TVK_POINTER;
		return value;
	}
	TNode *value=call( "__bbObjNew",global( "_t"+ident ) );
	value->valueKind=TVK_POINTER;
	if(!tempDecl) return value;

	DeclVarNode temp(tempDecl);
	TNode *result=temp.store(g,value);
	TNode *initializers=0;
	StructType *structType=sem_type->structType();
	for( int k=0;k<structType->fields->size();++k ){
		Decl *field=structType->fields->decls[k];
		if( !field->defType ) continue;
		TNode *fields=mem(temp.load(g));
		fields->valueKind=TVK_POINTER;
		TNode *dest=mem(add(fields,iconst(field->offset)));
		if( field->type==Type::float_type ) dest->valueKind=TVK_FLOAT32;
		else if( field->type==Type::string_type || field->type==Type::null_type ||
			field->type==Type::native_pointer_type || field->type->structType() ||
			field->type->vectorType() || field->type->listType() ) dest->valueKind=TVK_POINTER;
		else dest->valueKind=TVK_INT32;
		ConstNode *fieldValue=constValue(field->defType);
		TNode *initialize=move(fieldValue->translate(g),dest);
		delete fieldValue;
		initializers=initializers ? seq(initializers,initialize) : initialize;
	}
	if(initializers) result=seq(result,initializers);
	if(constructorCall) result=seq(result,constructorCall->translate(g));
	return seq(result,temp.load(g));
}

static string listElementDescriptor( Type *element ){
	if( element==Type::int_type ) return "__bbIntType";
	if( element==Type::float_type ) return "__bbFltType";
	if( element==Type::string_type ) return "__bbStrType";
	if( StructType *s=element->structType() ) return "_t"+s->ident;
	Node::ex( "List<T> element type is not supported" );
	return "";
}

ExprNode *MemberCallNode::semant( Environ *e ){
	receiver=receiver->semant(e);
	if( ListType *list=receiver->sem_type->listType() ){
		if( method!="add" && method!="remove" ) ex( "List<T> has no method '"+method+"'" );
		if( args->size()!=1 ) ex( "List<T>.Add and Remove require one parameter" );
		args->semant(e);
		args->exprs[0]=args->exprs[0]->castTo(list->elementType,e);
		tempDecl=e->decls->insertDecl(genLabel(),list->elementType,DECL_LOCAL);
		if( !tempDecl ) ex();
		listAdd=method=="add";
		listRemove=!listAdd;
		sem_type=Type::int_type;
		return this;
	}
	StructType *owner=receiver->sem_type->structType();
	if( !owner ) ex( "Method receiver must be a class or List<T>" );
	ExprSeqNode *callArgs=d_new ExprSeqNode();
	callArgs->push_back(receiver);receiver=0;
	for( int k=0;k<args->size();++k ){
		callArgs->push_back(args->exprs[k]);args->exprs[k]=0;
	}
	delete args;args=0;
	lowered=d_new CallNode(owner->ident+"_"+method,"",callArgs);
	lowered=static_cast<CallNode*>(lowered->semant(e));
	sem_type=lowered->sem_type;
	return this;
}

TNode *MemberCallNode::translate( Codegen *g ){
	if( lowered ) return lowered->translate(g);
	ListType *list=receiver->sem_type->listType();
	DeclVarNode temp(tempDecl);
	TNode *store=temp.store(g,args->exprs[0]->translate(g));
	TNode *value=call(listAdd ? "__bbListAdd" : "__bbListRemove",
		receiver->translate(g),temp.translate(g),global(listElementDescriptor(list->elementType)));
	value->valueKind=TVK_INT32;
	return d_new TNode(IR_SEQ,store,value);
}

ExprNode *MemberPropertyNode::semant( Environ *e ){
	receiver=receiver->semant(e);
	if( receiver->sem_type->listType() && member=="count" ){
		listCount=true;
		sem_type=Type::int_type;
		return this;
	}
	field=d_new FieldVarNode(receiver,member,"");
	receiver=0;
	field->semant(e);
	sem_type=field->sem_type;
	return this;
}

TNode *MemberPropertyNode::translate( Codegen *g ){
	if( listCount ) return call("__bbListCount",receiver->translate(g));
	return field->load(g);
}

////////////////////
// First of class //
////////////////////
ExprNode *FirstNode::semant( Environ *e ){
	sem_type=e->findType( ident );
	if( !sem_type ) ex( "custom type name name not found" );
	return this;
}

TNode *FirstNode::translate( Codegen *g ){
	TNode *value=call( "__bbObjFirst",global( "_t"+ident ) );
	value->valueKind=TVK_POINTER;
	return value;
}

///////////////////
// Last of class //
///////////////////
ExprNode *LastNode::semant( Environ *e ){
	sem_type=e->findType( ident );
	if( !sem_type ) ex( "custom type name not found" );
	return this;
}

TNode *LastNode::translate( Codegen *g ){
	TNode *value=call( "__bbObjLast",global( "_t"+ident ) );
	value->valueKind=TVK_POINTER;
	return value;
}

////////////////////
// Next of object //
////////////////////
ExprNode *AfterNode::semant( Environ *e ){
	expr=expr->semant( e );
	if( expr->sem_type==Type::null_type ) ex( "'After' cannot be used on 'Null'" );
	if( expr->sem_type->structType()==0 ) ex( "'After' must be used with a custom type object" );
	sem_type=expr->sem_type;
	return this;
}

TNode *AfterNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
	t=jumpf( t,"__bbNullObjEx" );
	TNode *value=call( "__bbObjNext",t );
	value->valueKind=TVK_POINTER;
	return value;
}

////////////////////
// Prev of object //
////////////////////
ExprNode *BeforeNode::semant( Environ *e ){
	expr=expr->semant( e );
	if( expr->sem_type==Type::null_type ) ex( "'Before' cannot be used with 'Null'" );
	if( expr->sem_type->structType()==0 ) ex( "'Before' must be used with a custom type object" );
	sem_type=expr->sem_type;
	return this;
}

TNode *BeforeNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
	t=jumpf( t,"__bbNullObjEx" );
	TNode *value=call( "__bbObjPrev",t );
	value->valueKind=TVK_POINTER;
	return value;
}

/////////////////
// Object cast //
/////////////////
ExprNode *ObjectCastNode::semant( Environ *e ){
	expr=expr->semant( e );
	expr=expr->castTo( Type::int_type,e );
	sem_type=e->findType( type_ident );
	if( !sem_type ) ex( "custom type name not found" );
	if( !sem_type->structType() ) ex( "type is not a custom type" );
	return this;
}

TNode *ObjectCastNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
	t=call( "__bbObjFromHandle",t,global( "_t"+sem_type->structType()->ident ) );
	t->valueKind=TVK_POINTER;
	return t;
}

///////////////////
// Object Handle //
///////////////////
ExprNode *ObjectHandleNode::semant( Environ *e ){
	expr=expr->semant( e );
	if( !expr->sem_type->structType() ) ex( "'ObjectHandle' must be used with an object" );
	sem_type=Type::int_type;
	return this;
}

TNode *ObjectHandleNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
	TNode *value=call( "__bbObjToHandle",t );
	value->valueKind=TVK_INT32;
	return value;
}
