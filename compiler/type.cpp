
#include "std.h"
#include "type.h"

static struct v_type : public Type{
	bool canCastTo( Type *t ){
		return t==Type::void_type;
	}
}v;

static struct i_type : public Type{
	bool intType(){ 
		return true; 
	}
	bool canCastTo( Type *t ){
		return t==Type::int_type || t==Type::float_type || t==Type::string_type
#ifdef BLITZ_TARGET_X64
			|| t==Type::native_pointer_type
#endif
			;
	}
	string name() { return "Int"; }
}i;

static struct f_type : public Type{
	bool floatType(){
		return true;
	}
	bool canCastTo( Type *t ){
		return t==Type::int_type || t==Type::float_type || t==Type::string_type;
	}
	string name() { return "Float"; }
}f;

static struct s_type : public Type{
	bool stringType(){
		return true;
	}
	bool canCastTo( Type *t ){
		return t==Type::int_type || t==Type::float_type || t==Type::string_type;
	}
	string name() { return "String"; }
}s;

static struct native_pointer_type_impl : public Type{
	string name() { return "Native pointer"; }
	bool canCastTo( Type *t ) {
		return t==this
#ifdef BLITZ_TARGET_X64
			|| t==Type::int_type
#endif
			;
	}
}nativePointer;

static struct inferred_type_impl : public Type{
	string name() { return "Inferred field"; }
}inferred;

bool StructType::canCastTo( Type *t ){
	return t==this || t==Type::null_type ||
		(this==Type::null_type && (t->structType() || t->listType() || t==Type::native_pointer_type));
}

bool VectorType::canCastTo( Type *t ){
	if( this==t ) return true;
	if( VectorType *v=t->vectorType() ){
		if( elementType!=v->elementType ) return false;
		if( sizes.size()!=v->sizes.size() ) return false;
		for( int k=0;k<sizes.size();++k ){
			if( sizes[k]!=v->sizes[k] ) return false;
		}
		return true;
	}
	return false;
}

bool ListType::canCastTo( Type *t ){
	return t==this || t==Type::null_type;
}

static StructType n( "Null" );

Type *Type::void_type=&v;
Type *Type::int_type=&i;
Type *Type::float_type=&f;
Type *Type::string_type=&s;
Type *Type::null_type=&n;
Type *Type::native_pointer_type=&nativePointer;
Type *Type::inferred_type=&inferred;
