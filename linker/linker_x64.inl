// X64.16 native x64 module linker with dynamically registered unwind metadata.
// Win32 continues to use the original BBModule implementation in linker.cpp.

#include "module_format.h"
#include "x64_unwind.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace {

using blitzdx::linker::X64RelocationKind;

struct X64SymbolRecord {
    std::uintptr_t value;
    bool absolute;
};

struct X64RelocationRecord {
    X64RelocationKind kind;
    std::uint32_t offset;
    std::string symbol;
    std::int64_t addend;
};

using blitzdx::linker::X64FunctionUnwindRecord;

static const std::size_t kX64FarBranchStubSize = 13;

static void x64ReportLinkError(const std::string &message) {
    OutputDebugStringA((message + "\r\n").c_str());
}

static void x64WriteFarBranchStub(void *destination, std::uintptr_t target) {
    std::uint8_t *bytes = static_cast<std::uint8_t *>(destination);
    bytes[0] = 0x49; // mov r11, imm64
    bytes[1] = 0xBB;
    std::memcpy(bytes + 2, &target, sizeof(target));
    bytes[10] = 0x41; // jmp r11
    bytes[11] = 0xFF;
    bytes[12] = 0xE3;
}

static void appendU32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 24));
}

static void appendU64(std::vector<std::uint8_t> &out, std::uint64_t value) {
    appendU32(out, static_cast<std::uint32_t>(value));
    appendU32(out, static_cast<std::uint32_t>(value >> 32));
}

static bool appendString(std::vector<std::uint8_t> &out, const std::string &value) {
    if (value.size() > (std::numeric_limits<std::uint32_t>::max)()) return false;
    appendU32(out, static_cast<std::uint32_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
    return true;
}

static bool patchPe32PlusEntryPoint(const char *filename, std::uint32_t entryRva) {
    std::fstream file(filename, std::ios::in | std::ios::out | std::ios::binary);
    if (!file.is_open()) return false;

    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < static_cast<std::streamoff>(sizeof(IMAGE_DOS_HEADER))) return false;

    IMAGE_DOS_HEADER dos = {};
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char *>(&dos), sizeof(dos));
    if (!file.good() || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0) return false;

    const std::streamoff ntOffset = static_cast<std::streamoff>(dos.e_lfanew);
    const std::streamoff minimumNtSize = sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) + sizeof(IMAGE_OPTIONAL_HEADER64);
    if (ntOffset > fileSize || minimumNtSize > fileSize - ntOffset) return false;

    DWORD signature = 0;
    IMAGE_FILE_HEADER fileHeader = {};
    IMAGE_OPTIONAL_HEADER64 optionalHeader = {};

    file.seekg(ntOffset, std::ios::beg);
    file.read(reinterpret_cast<char *>(&signature), sizeof(signature));
    file.read(reinterpret_cast<char *>(&fileHeader), sizeof(fileHeader));
    file.read(reinterpret_cast<char *>(&optionalHeader), sizeof(optionalHeader));
    if (!file.good()) return false;

    if (signature != IMAGE_NT_SIGNATURE ||
        fileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        fileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
        optionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }

    optionalHeader.AddressOfEntryPoint = entryRva;
    fileHeader.Characteristics |= IMAGE_FILE_EXECUTABLE_IMAGE;
    fileHeader.Characteristics &= static_cast<WORD>(~IMAGE_FILE_DLL);

    file.seekp(ntOffset + sizeof(DWORD), std::ios::beg);
    file.write(reinterpret_cast<const char *>(&fileHeader), sizeof(fileHeader));
    file.write(reinterpret_cast<const char *>(&optionalHeader), sizeof(optionalHeader));
    file.flush();
    return file.good();
}

class BBModule64 : public Module {
public:
    BBModule64() : code_(), symbols_(), relocations_(), functionUnwinds_(),
        executable_(0), linked_(false), unwindTable_(0), unwindRegistered_(false) {}

    virtual ~BBModule64() {
        if (unwindRegistered_ && unwindTable_ && !RtlDeleteFunctionTable(unwindTable_)) return;
        if (executable_) VirtualFree(executable_, 0, MEM_RELEASE);
    }

    virtual void *link(Module *libs) {
        if (linked_) return executable_;
        if (code_.empty()) {
            x64ReportLinkError("Generated module is empty");
            return 0;
        }

        if (relocations_.size() >
            ((std::numeric_limits<std::uint32_t>::max)() - code_.size()) / kX64FarBranchStubSize) {
            x64ReportLinkError("Generated x64 module is too large");
            return 0;
        }
        const std::size_t maxLinkedCodeSize = code_.size() + relocations_.size() * kX64FarBranchStubSize;
        std::size_t allocationSize = 0;
        if (!blitzdx::linker::x64UnwindAllocationSize(
                maxLinkedCodeSize, functionUnwinds_.size(), &allocationSize)) {
            x64ReportLinkError("Unable to size x64 unwind metadata");
            return 0;
        }
        executable_ = VirtualAlloc(0, allocationSize, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
        if (!executable_) {
            x64ReportLinkError("Unable to allocate executable memory");
            return 0;
        }
        std::memcpy(executable_, &code_[0], code_.size());
        linked_ = true;
        if (!blitzdx::linker::x64BuildFunctionTable(executable_,
                static_cast<std::uint32_t>(maxLinkedCodeSize), functionUnwinds_, &unwindTable_)) {
            x64ReportLinkError("Invalid x64 function unwind metadata");
            VirtualFree(executable_, 0, MEM_RELEASE);
            executable_ = 0; linked_ = false; unwindTable_ = 0;
            return 0;
        }

        std::size_t trampolineBytesUsed = 0;
        for (std::size_t i = 0; i < relocations_.size(); ++i) {
            const X64RelocationRecord &relocation = relocations_[i];
            std::uintptr_t target = 0;
            if (!resolveSymbol(relocation.symbol, libs, &target)) {
                const std::string message = "Symbol '" + relocation.symbol + "' not found";
                x64ReportLinkError(message);
                VirtualFree(executable_, 0, MEM_RELEASE);
                executable_ = 0;
                linked_ = false;
                return 0;
            }

            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(executable_);
            if (relocation.kind == X64RelocationKind::Relative32) {
                if (relocation.offset > code_.size() || code_.size() - relocation.offset < sizeof(std::int32_t)) {
                    x64ReportLinkError("Invalid x64 relative relocation offset");
                    VirtualFree(executable_, 0, MEM_RELEASE);
                    executable_ = 0;
                    linked_ = false;
                    return 0;
                }
                const std::uintptr_t patchAddress = base + relocation.offset;
                std::int32_t current = 0;
                std::memcpy(&current, reinterpret_cast<const void *>(patchAddress), sizeof(current));
                const std::int64_t patched = static_cast<std::int64_t>(current) +
                    static_cast<std::int64_t>(target) - static_cast<std::int64_t>(patchAddress);
                std::int64_t finalDisplacement = patched;
                if (patched < (std::numeric_limits<std::int32_t>::min)() ||
                    patched > (std::numeric_limits<std::int32_t>::max)()) {
                    const std::size_t trampolineOffset = code_.size() + trampolineBytesUsed;
                    const std::uintptr_t trampolineAddress = base + trampolineOffset;
                    const std::int64_t trampolineDisplacement = static_cast<std::int64_t>(current) +
                        static_cast<std::int64_t>(trampolineAddress) - static_cast<std::int64_t>(patchAddress);
                    if (trampolineBytesUsed > maxLinkedCodeSize - code_.size() - kX64FarBranchStubSize ||
                        trampolineDisplacement < (std::numeric_limits<std::int32_t>::min)() ||
                        trampolineDisplacement > (std::numeric_limits<std::int32_t>::max)()) {
                        x64ReportLinkError("Unable to place an x64 far-branch stub");
                        VirtualFree(executable_, 0, MEM_RELEASE);
                        executable_ = 0;
                        linked_ = false;
                        return 0;
                    }
                    x64WriteFarBranchStub(reinterpret_cast<void *>(trampolineAddress), target);
                    trampolineBytesUsed += kX64FarBranchStubSize;
                    finalDisplacement = trampolineDisplacement;
                }
                const std::int32_t value = static_cast<std::int32_t>(finalDisplacement);
                std::memcpy(reinterpret_cast<void *>(patchAddress), &value, sizeof(value));
            } else if (relocation.kind == X64RelocationKind::Absolute64) {
                if (relocation.offset > code_.size() || code_.size() - relocation.offset < sizeof(std::uint64_t)) {
                    x64ReportLinkError("Invalid x64 absolute relocation offset");
                    VirtualFree(executable_, 0, MEM_RELEASE);
                    executable_ = 0;
                    linked_ = false;
                    return 0;
                }
                std::uint64_t current = 0;
                std::memcpy(&current, reinterpret_cast<const void *>(base + relocation.offset), sizeof(current));
                const std::uint64_t patched = current + static_cast<std::uint64_t>(target) +
                    static_cast<std::uint64_t>(relocation.addend);
                std::memcpy(reinterpret_cast<void *>(base + relocation.offset), &patched, sizeof(patched));
            } else {
                x64ReportLinkError("Unsupported x64 relocation type");
                VirtualFree(executable_, 0, MEM_RELEASE);
                executable_ = 0;
                linked_ = false;
                return 0;
            }
        }
        if (unwindTable_) {
            if (!RtlAddFunctionTable(unwindTable_, static_cast<DWORD>(functionUnwinds_.size()),
                    static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(executable_)))) {
                x64ReportLinkError("Windows rejected generated x64 unwind metadata");
                VirtualFree(executable_, 0, MEM_RELEASE);
                executable_ = 0; linked_ = false; unwindTable_ = 0;
                return 0;
            }
            unwindRegistered_ = true;
        }
        FlushInstructionCache(GetCurrentProcess(), executable_, code_.size() + trampolineBytesUsed);
        return executable_;
    }

    virtual bool createExe(const char *exeFile, const char *dllFile) {
        if (!exeFile || !*exeFile || !dllFile || !*dllFile) return false;
        if (code_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            symbols_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            relocations_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            functionUnwinds_.empty() ||
            functionUnwinds_.size() > (std::numeric_limits<std::uint32_t>::max)()) return false;

        HMODULE runtimeModule = LoadLibraryA(dllFile);
        if (!runtimeModule) return false;
        FARPROC entryPoint = GetProcAddress(runtimeModule, "bbWinMain");
        if (!entryPoint) {
            FreeLibrary(runtimeModule);
            return false;
        }
        const std::uintptr_t entryAddress = reinterpret_cast<std::uintptr_t>(entryPoint);
        const std::uintptr_t imageBase = reinterpret_cast<std::uintptr_t>(runtimeModule);
        if (entryAddress < imageBase || entryAddress - imageBase > (std::numeric_limits<std::uint32_t>::max)()) {
            FreeLibrary(runtimeModule);
            return false;
        }
        const std::uint32_t entryRva = static_cast<std::uint32_t>(entryAddress - imageBase);
        FreeLibrary(runtimeModule);

        std::vector<std::uint8_t> payload;
        payload.insert(payload.end(), blitzdx::linker::kX64ModuleMagic,
                       blitzdx::linker::kX64ModuleMagic + sizeof(blitzdx::linker::kX64ModuleMagic));
        appendU32(payload, blitzdx::linker::kX64ModuleVersion);
        appendU32(payload, static_cast<std::uint32_t>(code_.size()));

        std::uint32_t localSymbolCount = 0;
        for (std::map<std::string, X64SymbolRecord>::const_iterator it = symbols_.begin();
             it != symbols_.end(); ++it) {
            if (!it->second.absolute) ++localSymbolCount;
        }
        appendU32(payload, localSymbolCount);
        appendU32(payload, static_cast<std::uint32_t>(relocations_.size()));
        appendU32(payload, static_cast<std::uint32_t>(functionUnwinds_.size()));
        payload.insert(payload.end(), code_.begin(), code_.end());

        for (std::map<std::string, X64SymbolRecord>::const_iterator it = symbols_.begin();
             it != symbols_.end(); ++it) {
            if (it->second.absolute) continue;
            if (it->second.value > (std::numeric_limits<std::uint32_t>::max)()) return false;
            appendU32(payload, static_cast<std::uint32_t>(it->second.value));
            if (!appendString(payload, it->first)) return false;
        }

        for (std::size_t i = 0; i < relocations_.size(); ++i) {
            const X64RelocationRecord &relocation = relocations_[i];
            appendU32(payload, static_cast<std::uint32_t>(relocation.kind));
            appendU32(payload, relocation.offset);
            if (!appendString(payload, relocation.symbol)) return false;
            appendU64(payload, static_cast<std::uint64_t>(relocation.addend));
        }
        for (std::size_t i = 0; i < functionUnwinds_.size(); ++i) {
            appendU32(payload, functionUnwinds_[i].beginOffset);
            appendU32(payload, functionUnwinds_[i].endOffset);
            appendU32(payload, functionUnwinds_[i].frameBytes);
        }
        if (payload.size() > (std::numeric_limits<DWORD>::max)()) return false;

        if (!CopyFileA(dllFile, exeFile, FALSE)) return false;

        HANDLE update = BeginUpdateResourceA(exeFile, FALSE);
        if (!update) {
            DeleteFileA(exeFile);
            return false;
        }

        const BOOL resourceUpdated = UpdateResourceA(
            update, RT_RCDATA, MAKEINTRESOURCEA(1111),
            MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
            payload.empty() ? 0 : &payload[0], static_cast<DWORD>(payload.size()));
        const BOOL resourceCommitted = EndUpdateResourceA(update, resourceUpdated ? FALSE : TRUE);
        if (!resourceUpdated || !resourceCommitted) {
            DeleteFileA(exeFile);
            return false;
        }

        if (!patchPe32PlusEntryPoint(exeFile, entryRva)) {
            DeleteFileA(exeFile);
            return false;
        }
        return true;
    }

    virtual int getPC() {
        if (code_.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) return -1;
        return static_cast<int>(code_.size());
    }

    virtual void emit(int byte) { code_.push_back(static_cast<std::uint8_t>(byte)); }
    virtual void emitw(int word) {
        code_.push_back(static_cast<std::uint8_t>(word));
        code_.push_back(static_cast<std::uint8_t>(static_cast<unsigned int>(word) >> 8));
    }
    virtual void emitd(int dword) {
        const std::uint32_t value = static_cast<std::uint32_t>(dword);
        appendU32(code_, value);
    }
    virtual void emitx(void *data, int size) {
        if (!data || size <= 0) return;
        const std::uint8_t *begin = static_cast<const std::uint8_t *>(data);
        code_.insert(code_.end(), begin, begin + size);
    }

    virtual bool addSymbol(const char *symbol, int offset) {
        if (!symbol || !*symbol || offset < 0 || static_cast<std::size_t>(offset) > code_.size()) return false;
        X64SymbolRecord record;
        record.value = static_cast<std::uintptr_t>(offset);
        record.absolute = false;
        return symbols_.insert(std::make_pair(std::string(symbol), record)).second;
    }

    virtual bool addSymbolAddress(const char *symbol, std::uintptr_t address) {
        if (!symbol || !*symbol || !address) return false;
        X64SymbolRecord record;
        record.value = address;
        record.absolute = true;
        return symbols_.insert(std::make_pair(std::string(symbol), record)).second;
    }

    virtual bool addReloc(const char *symbol, int offset, bool pcRelative) {
        if (!symbol || !*symbol || offset < 0) return false;
        X64RelocationRecord relocation;
        relocation.kind = pcRelative ? X64RelocationKind::Relative32 : X64RelocationKind::Absolute64;
        relocation.offset = static_cast<std::uint32_t>(offset);
        relocation.symbol = symbol;
        relocation.addend = 0;
        relocations_.push_back(relocation);
        return true;
    }

    virtual bool addReloc64(const char *symbol, int offset, std::int64_t addend) {
        if (!symbol || !*symbol || offset < 0) return false;
        X64RelocationRecord relocation;
        relocation.kind = X64RelocationKind::Absolute64;
        relocation.offset = static_cast<std::uint32_t>(offset);
        relocation.symbol = symbol;
        relocation.addend = addend;
        relocations_.push_back(relocation);
        return true;
    }

    virtual bool addFunctionUnwind(int beginOffset, int endOffset, int frameBytes) {
        if (beginOffset < 0 || endOffset <= beginOffset || frameBytes < 0 ||
            (frameBytes & 15) != 0 || static_cast<std::size_t>(endOffset) > code_.size()) return false;
        if (!functionUnwinds_.empty() &&
            static_cast<std::uint32_t>(beginOffset) < functionUnwinds_.back().endOffset) return false;
        X64FunctionUnwindRecord record;
        record.beginOffset = static_cast<std::uint32_t>(beginOffset);
        record.endOffset = static_cast<std::uint32_t>(endOffset);
        record.frameBytes = static_cast<std::uint32_t>(frameBytes);
        functionUnwinds_.push_back(record);
        return true;
    }

    virtual bool findSymbol(const char *symbol, int *value) {
        if (!value) return false;
        std::uintptr_t address = 0;
        if (!findSymbolAddress(symbol, &address) ||
            address > static_cast<std::uintptr_t>((std::numeric_limits<int>::max)())) return false;
        *value = static_cast<int>(address);
        return true;
    }

    virtual bool findSymbolAddress(const char *symbol, std::uintptr_t *value) {
        if (!symbol || !value) return false;
        std::map<std::string, X64SymbolRecord>::const_iterator it = symbols_.find(symbol);
        if (it == symbols_.end()) return false;
        if (it->second.absolute) {
            *value = it->second.value;
        } else {
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(executable_);
            *value = base + it->second.value;
        }
        return true;
    }

private:
    std::vector<std::uint8_t> code_;
    std::map<std::string, X64SymbolRecord> symbols_;
    std::vector<X64RelocationRecord> relocations_;
    std::vector<X64FunctionUnwindRecord> functionUnwinds_;
    void *executable_;
    bool linked_;
    PRUNTIME_FUNCTION unwindTable_;
    bool unwindRegistered_;

    bool resolveSymbol(const std::string &name, Module *libs, std::uintptr_t *value) {
        if (findSymbolAddress(name.c_str(), value)) return true;
        return libs && libs->findSymbolAddress(name.c_str(), value);
    }
};

} // namespace

int Linker::version() { return VERSION; }

Module *Linker::createModule() { return d_new BBModule64(); }

void Linker::deleteModule(Module *module) { delete module; }

Linker *_cdecl linkerGetLinker() {
    static Linker linker;
    return &linker;
}
