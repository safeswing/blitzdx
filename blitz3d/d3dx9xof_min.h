#ifndef BLITZDX_D3DX9XOF_MIN_H
#define BLITZDX_D3DX9XOF_MIN_H

// Minimal declarations for the D3DX9 X-File parser COM API.
// The official D3DX9Xof.h includes the full D3DX9 umbrella header, which
// brings Direct3D 9 device/math declarations into this Direct3D 7-based
// translation unit. BlitzDX only needs the X-File parser interfaces below.
// These declarations preserve the ID3DXFile COM vtable layout.

#include <windows.h>
#include <unknwn.h>

typedef DWORD D3DXF_FILELOADOPTIONS;
#define D3DXF_FILELOAD_FROMFILE 0x00L

struct ID3DXFileEnumObject;
struct ID3DXFileData;
struct ID3DXFileSaveObject;
struct ID3DXFileSaveData;

struct ID3DXFile : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateEnumObject(
        LPCVOID source, D3DXF_FILELOADOPTIONS options,
        ID3DXFileEnumObject **enumerator) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSaveObject(
        LPCVOID destination, DWORD saveOptions, DWORD fileFormat,
        ID3DXFileSaveObject **saveObject) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterTemplates(
        LPCVOID templates, SIZE_T size) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterEnumTemplates(
        ID3DXFileEnumObject *enumerator) = 0;
};

struct ID3DXFileEnumObject : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetFile(ID3DXFile **file) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChildren(SIZE_T *count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChild(
        SIZE_T index, ID3DXFileData **child) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDataObjectById(
        REFGUID id, ID3DXFileData **data) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDataObjectByName(
        LPCSTR name, ID3DXFileData **data) = 0;
};

struct ID3DXFileData : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetEnum(
        ID3DXFileEnumObject **enumerator) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetName(
        LPSTR name, SIZE_T *size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetId(LPGUID id) = 0;
    virtual HRESULT STDMETHODCALLTYPE Lock(
        SIZE_T *size, LPCVOID *data) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unlock() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetType(GUID *type) = 0;
    virtual BOOL STDMETHODCALLTYPE IsReference() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChildren(SIZE_T *count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChild(
        SIZE_T index, ID3DXFileData **child) = 0;
};

// D3DXFileCreate is exported by D3DX9_43.dll and resolved through d3dx9.lib.
extern "C" HRESULT WINAPI D3DXFileCreate(ID3DXFile **file);

#endif // BLITZDX_D3DX9XOF_MIN_H
