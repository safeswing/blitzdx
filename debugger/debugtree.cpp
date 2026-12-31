
#include "stdafx.h"
#include "debugtree.h"
#include "prefs.h"

#include "../bbruntime/basic.h"

#ifdef _WIN64
#include <cstdint>
#endif

IMPLEMENT_DYNAMIC( DebugTree,CTreeCtrl )
BEGIN_MESSAGE_MAP( DebugTree,CTreeCtrl )
	ON_WM_CREATE()
END_MESSAGE_MAP()

DebugTree::DebugTree():st_nest(0){
}

DebugTree::~DebugTree(){
}

int DebugTree::OnCreate( LPCREATESTRUCT lpCreateStruct ){
	CTreeCtrl::OnCreate( lpCreateStruct );

	SetBkColor( prefs.rgb_bkgrnd );
	SetTextColor( prefs.rgb_default );
	SetFont( &prefs.debugFont );

	return 0;
}

static string typeTag( Type *t ){
	if( t->intType() ) return "";
	if( t->floatType() ) return "#";
	if( t->stringType() ) return "$";
	if( StructType *s=t->structType() ) return "."+s->ident;
	if( VectorType *v=t->vectorType() ){
		string s=typeTag( v->elementType )+"[";
		for( int k=0;k<v->sizes.size();++k ){
			if( k ) s+=",";
			s+=itoa( v->sizes[k]-1 );
		}
		return s+"]";
	}
	return "";
}

static bool readDebugMemory(const void *address,void *value,size_t size){
	if(!address || !value || !size) return false;
	SIZE_T bytesRead=0;
	return ReadProcessMemory(GetCurrentProcess(),address,value,size,&bytesRead) && bytesRead==size;
}

HTREEITEM DebugTree::insertVar( void *var,Decl *d,const string &name,HTREEITEM it,HTREEITEM parent ){

	string s=name;

	ConstType *ct=d->type->constType();
	StructType *st=d->type->structType();
	VectorType *vt=d->type->vectorType();

	if( ct ){
		Type *t=ct->valueType;
		s+=typeTag(t);
		if( t->intType() ){
			s+="="+itoa( ct->intValue );
		}else if( t->floatType() ){
			s+="="+ftoa( ct->floatValue );
		}else if( t->stringType() ){
			s+="=\""+ct->stringValue+'\"';
		}
	}else if( var ){
		Type *t=d->type;
		s+=typeTag( t );
		if( t->intType() ){
			int value=0;
			if(readDebugMemory(var,&value,sizeof(value))) s+="="+itoa(value);
		}else if( t->floatType() ){
			float value=0.0f;
			if(readDebugMemory(var,&value,sizeof(value))) s+="="+ftoa(value);
		}else if( t->stringType() ){
			BBStr *str=0;
			if(readDebugMemory(var,&str,sizeof(str))) s+=str?"=\"<string>\"":"=\"\"";
		}else if( st ){
			void *object=0;
			if(!readDebugMemory(var,&object,sizeof(object))) s+=" (unavailable)";
			else if(!object) s+=" (Null)";
			else s+=" (object)";
			// Object field inspection used to dereference runtime object memory
			// directly. Keep the debugger stable until runtime/type layouts can be
			// validated across the compiler and debugger modules.
			var=0;
		}
	}

	if( it ){
		if( GetItemText( it )!=s.c_str() ){
			SetItemText( it,s.c_str() );
		}
	}else{
		it=InsertItem( s.c_str(),parent );
	}

	++st_nest;
	if( st ){
		if( var ){
			if( st_nest<4 ){
				HTREEITEM st_it=GetChildItem( it );
				for( int k=0;k<st->fields->size();++k ){
					Decl *st_d=st->fields->decls[k];
					void *st_var=(char*)var+st_d->offset;

					char name[256];
					st_d->getName( name );

					st_it=insertVar( st_var,st_d,name,st_it,it );
				}
			}
		}else{
			while( HTREEITEM t=GetChildItem( it ) ){
				DeleteItem( t );
			}
		}
	}
	--st_nest;

	return it ? GetNextSiblingItem( it ) : 0;
}

/******************************* CONSTS ***********************************/

ConstsTree::ConstsTree(){
}

void ConstsTree::reset( Environ *env ){

	HTREEITEM it=GetChildItem( TVI_ROOT );

	for( int k=0;k<env->decls->size();++k ){

		Decl *d=env->decls->decls[k];
		if( !(d->kind & (DECL_GLOBAL) ) ) continue;
		if( d->type->constType() ){

			char name[256];
			d->getName( name );

			it=insertVar( 0,d,name,it,TVI_ROOT );
		}
	}
}

/******************************* GLOBALS **********************************/

GlobalsTree::GlobalsTree():module(0),envron(0){
}

void GlobalsTree::reset( Module *mod,Environ *env ){
	module=mod;
	envron=env;
}

void GlobalsTree::refresh(){
	if( !module || !envron ) return;

	HTREEITEM it=GetChildItem( TVI_ROOT );

	for( int k=0;k<envron->decls->size();++k ){
		Decl *d=envron->decls->decls[k];
		if( !(d->kind & (DECL_GLOBAL) ) ) continue;
		if( !d->type->constType() ){

			char name[256];
			d->getName( name );

			void *var=0;
#ifdef _WIN64
		std::uintptr_t address=0;
		if( module->findSymbolAddress( ("_v"+string(name)).c_str(),&address ) )
			var=reinterpret_cast<void*>(address);
#else
			module->findSymbol( ("_v"+string(name)).c_str(),(int*)&var );
#endif
			it=insertVar( var,d,name,it,TVI_ROOT );
		}
	}
}

/******************************** LOCALS **********************************/

LocalsTree::LocalsTree():envron(0){
}

void LocalsTree::reset( Environ *env ){
	envron=env;
}

void LocalsTree::refresh(){
	if( !envron || !frames.size() ) return;

	HTREEITEM item=GetChildItem( TVI_ROOT );

	int n=0;
	for( n=0;n<frames.size();++n ){
		if( !item || item!=frames[n].item ) break;
		item=GetNextSiblingItem( item );
	}

	while( item ){
		HTREEITEM next=GetNextSiblingItem( item );
		DeleteItem( item );
		item=next;
	}

	for( ;n<frames.size();++n ){
		item=frames[n].item=InsertItem( frames[n].func,TVI_ROOT,TVI_LAST );
		if( n<frames.size()-1 ) refreshFrame( frames[n] );
	}

	refreshFrame( frames.back() );
}

void LocalsTree::refreshFrame( const Frame &f ){

	HTREEITEM it=GetChildItem( f.item );

	int localCount=0;
	for( int n=0;n<f.env->decls->size();++n ){
		Decl *d=f.env->decls->decls[n];
		if( d->kind & DECL_LOCAL ) ++localCount;
	}
	for( int n=0;n<f.env->decls->size();++n ){
		Decl *d=f.env->decls->decls[n];
		if( !(d->kind & (DECL_LOCAL|DECL_PARAM) ) ) continue;

		char name[256];
		d->getName( name );

		if( !isalpha( name[0] ) ) continue;
		char *address;
#ifdef _WIN64
		int displacement;
		if( d->kind & DECL_PARAM ) {
			const int parameterIndex=(d->offset-20)/4;
			displacement=-(localCount*8+8+parameterIndex*8);
		}else displacement=d->offset*2;
		address=(char*)f.frame+displacement;
#else
		address=(char*)f.frame+d->offset;
#endif
		it=insertVar( address,d,name,it,f.item );
	}
}

void LocalsTree::pushFrame( void *f,void *e,const char *func ){
	frames.push_back( Frame( f,(Environ*)e,func ) );
}

void LocalsTree::popFrame(){
	frames.pop_back();
}

