
#include "std.h"
#include "nodes.h"

static TNodeValueKind valueKindForType(Type *type) {
	if (type == Type::float_type) return TVK_FLOAT32;
	if (type == Type::string_type || type == Type::null_type || type == Type::native_pointer_type ||
		type->structType() || type->vectorType() || type->listType()) return TVK_POINTER;
	return TVK_INT32;
}

//////////////////////////////////
// Common get/set for variables //
//////////////////////////////////
TNode *VarNode::load( Codegen *g ){
	TNode *t=translate( g );
	if( sem_type==Type::string_type ) {
		TNode *value=call( "__bbStrLoad",t );
		value->valueKind=TVK_POINTER;
		return value;
	}
	TNode *value=mem( t );
	value->valueKind=valueKindForType(sem_type);
	return value;
}

TNode *VarNode::store( Codegen *g,TNode *n ){
	TNode *t=translate( g );
	if( sem_type->structType() ) return call( "__bbObjStore",t,n );
	if( sem_type->listType() ) return call( "__bbListStore",t,n );
	if( sem_type==Type::string_type ) return call( "__bbStrStore",t,n );
	TNode *dest=mem( t );
	dest->valueKind=valueKindForType(sem_type);
	return move( n,dest );
}

bool VarNode::isObjParam(){
	return false;
}

//////////////////
// Declared var //
//////////////////
void DeclVarNode::semant( Environ *e ){
}

TNode *DeclVarNode::translate( Codegen *g ){
	if( sem_decl->kind==DECL_GLOBAL ) return global( "_v"+sem_decl->name );
	return local( sem_decl->offset );
}

TNode *DeclVarNode::store( Codegen *g,TNode *n ){
	if( isObjParam() ){
		TNode *t=translate( g );
		TNode *dest=mem( t );
		dest->valueKind=TVK_POINTER;
		return move( n,dest );
	}
	return VarNode::store( g,n );
}

bool DeclVarNode::isObjParam(){
	return (sem_type->structType() || sem_type->listType()) && sem_decl->kind==DECL_PARAM;
}

///////////////
// Ident var //
///////////////
void IdentVarNode::semant( Environ *e ){
	if( sem_decl ) return;
	Type *t=tagType( tag,e );if( !t ) t=Type::int_type;
	sem_decl=e->findDecl( ident );
	if( !sem_decl && namespaceFallback.size() ) sem_decl=e->findDecl(namespaceFallback+ident);
	if( sem_decl ){
		if( !(sem_decl->kind&(DECL_GLOBAL|DECL_LOCAL|DECL_PARAM)) ){
			ex( "Identifier '"+sem_decl->name+"' may not be used like this" );
		}
		Type *ty=sem_decl->type;
		if( ty->constType() ) ty=ty->constType()->valueType;
		if( tag.size() && t!=ty ) ex( "Variable type mismatch" );
	}else{
		//ugly auto decl!
		sem_decl=e->decls->insertDecl( ident,t,DECL_LOCAL );
	}
	sem_type=sem_decl->type;
}

/////////////////
// Indexed Var //
/////////////////
void ArrayVarNode::semant( Environ *e ){
	exprs->semant( e );
	exprs->castTo( Type::int_type,e );
	Type *t=e->findType( tag );
	sem_decl=e->findDecl( ident );
	if( !sem_decl || !(sem_decl->kind&DECL_ARRAY) ) ex( "Array not found" );
	ArrayType *a=sem_decl->type->arrayType();
	if( t && t!=a->elementType ) ex( "array type mismtach" );
	if( a->dims!=exprs->size() ) ex( "incorrect number of dimensions" );
	sem_type=a->elementType;
}

TNode *ArrayVarNode::translate( Codegen *g ){
	TNode *t=0;
#ifdef _WIN64
	int scaleBase=24;
#else
	int scaleBase=12;
#endif
	for( int k=0;k<exprs->size();++k ){
		TNode *e=exprs->exprs[k]->translate( g );
		if( k ){
			TNode *s=mem( add( global( "_a"+ident ),iconst( scaleBase+(k-1)*4 ) ) );
			e=add( t,mul( e,s ) );
		}
		// Bounds checks protect release builds too. The unsigned >= codegen
		// also rejects negative indices before they can address memory before
		// the array.
		TNode *s=mem( add( global( "_a"+ident ),iconst( scaleBase+k*4 ) ) );
		t=jumpge( e,s,"__bbArrayBoundsEx" );
	}
	TNode *arrayBase=mem( global( "_a"+ident ) );
	arrayBase->valueKind=TVK_POINTER;
	int elementSize=4;
#ifdef _WIN64
	Type *elementType=sem_decl->type->arrayType()->elementType;
	if( elementType==Type::string_type || elementType==Type::null_type ||
		elementType->structType() || elementType->vectorType() ) elementSize=8;
#endif
	t=add( arrayBase,mul( t,iconst( elementSize ) ) );
	return t;
}

///////////////
// Field var //
///////////////
void FieldVarNode::semant( Environ *e ){
	expr=expr->semant( e );
	StructType *s=expr->sem_type->structType();
	if( !s ) ex( "Variable must be a Type (got "+expr->sem_type->name()+")" );
	sem_field=s->fields->findDecl( ident );
	if( !sem_field ) ex( "Type field not found" );
	sem_type=sem_field->type==Type::inferred_type ? Type::int_type : sem_field->type;
}

bool FieldVarNode::hasInferredType() const{
	return sem_field && sem_field->type==Type::inferred_type;
}

void FieldVarNode::inferType( Type *type ){
	if( hasInferredType() && type ) sem_field->type=sem_type=type;
}

TNode *FieldVarNode::translate( Codegen *g ){
	TNode *t=expr->translate( g );
	// Null checks are safety guards, not debugger-only instrumentation.
	t=jumpf( t,"__bbNullObjEx" );
	t=mem( t );	t->valueKind=TVK_POINTER;
	t=jumpf( t,"__bbNullObjEx" );
	// Blitz objects store their user fields in the block referenced by
	// BBObj::fields; the object header itself is not the field block.
	t=mem( t );	t->valueKind=TVK_POINTER;
	return add( t,iconst( sem_field->offset ) );
}

////////////////
// Vector var //
////////////////
void VectorVarNode::semant( Environ *e ){
	expr=expr->semant( e );
	if( ListType *list=expr->sem_type->listType() ){
		if( exprs->size()!=1 ) ex( "List<T> index requires one subscript" );
		exprs->semant(e);
		exprs->castTo(Type::int_type,e);
		vec_type=0;
		sem_type=list->elementType;
		return;
	}
	vec_type=expr->sem_type->vectorType();
	if( !vec_type ) ex( "Variable must be a Blitz array" );
	if( vec_type->sizes.size()!=exprs->size() ) ex( "Incorrect number of subscripts" );
	exprs->semant( e );
	exprs->castTo( Type::int_type,e );
	for( int k=0;k<exprs->size();++k ){
		if( ConstNode *t=exprs->exprs[k]->constNode() ){
			if( t->intValue()<0 || t->intValue()>=vec_type->sizes[k] ){
				ex( "Blitz array subscript out of range" );
			}
		}
	}
	sem_type=vec_type->elementType;
}

TNode *VectorVarNode::translate( Codegen *g ){
	if( ListType *list=expr->sem_type->listType() ){
		(void)list;
		TNode *value=call("__bbListAt",expr->translate(g),exprs->exprs[0]->translate(g));
		value->valueKind=TVK_POINTER;
		return value;
	}
	int sz=4;
#ifdef _WIN64
	Type *elementType=vec_type->elementType;
	if( elementType==Type::string_type || elementType==Type::null_type ||
		elementType->structType() || elementType->vectorType() ) sz=8;
#endif
	TNode *t=0;
	for( int k=0;k<exprs->size();++k ){
		TNode *p;
		ExprNode *e=exprs->exprs[k];
		if( ConstNode *t=e->constNode() ){
			p=iconst( t->intValue() * sz );
		}else{
			p=e->translate( g );
			p=jumpge( p,iconst( vec_type->sizes[k] ),"__bbVecBoundsEx" );
			p=mul( p,iconst( sz ) );
		}
		sz=sz*vec_type->sizes[k];
		t=t ? add( t,p ) : p;
	}
	TNode *base=expr->translate( g );
	base->valueKind=TVK_POINTER;
	return add( t,base );
}
