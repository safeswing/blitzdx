
#ifndef LINKER_H
#define LINKER_H

#include <cstdint>

class Module{
public:
	virtual ~Module(){}

	virtual void *link( Module *libs )=0;
	virtual bool createExe( const char *exe_file,const char *dll_file )=0;

	virtual int getPC()=0;

	virtual void emit( int byte )=0;
	virtual void emitw( int word )=0;
	virtual void emitd( int dword )=0;
	virtual void emitx( void *data,int sz )=0;

	virtual bool addSymbol( const char *sym,int pc )=0;
	virtual bool addReloc( const char *dest_sym,int pc,bool pcrel )=0;

	virtual bool findSymbol( const char *sym,int *pc )=0;

    // Width-aware extensions. Default implementations preserve the legacy Win32 ABI.
    virtual bool addSymbolAddress( const char *sym,std::uintptr_t address ){
        return addSymbol( sym,static_cast<int>( static_cast<std::uint32_t>( address ) ) );
    }
    virtual bool addReloc64( const char *sym,int offset,std::int64_t addend ){
        (void)sym; (void)offset; (void)addend; return false;
    }
#ifdef _WIN64
    virtual bool addFunctionUnwind(int beginOffset, int endOffset, int frameBytes) {
        (void)beginOffset; (void)endOffset; (void)frameBytes; return false;
    }
#endif
    virtual bool findSymbolAddress( const char *sym,std::uintptr_t *address ){
        if( !address ) return false;
        int value=0;
        if( !findSymbol( sym,&value ) ) return false;
        *address=static_cast<std::uintptr_t>( static_cast<std::uint32_t>( value ) );
        return true;
    }
};

class Linker{
public:
	virtual int version();
	virtual Module *createModule();
	virtual void deleteModule( Module *mod );
};

extern "C" _declspec(dllexport) Linker * _cdecl linkerGetLinker();

#endif
