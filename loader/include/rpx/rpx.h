// RPX/RPL loader: parses Wii U executables (big-endian ELF32 PowerPC with
// Cafe-specific section types and zlib-compressed sections).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <stdexcept>

namespace rpx {

// ELF / RPL constants
constexpr uint16_t ET_CAFE_RPL       = 0xFE01;
constexpr uint8_t  ELFOSABI_CAFE     = 0xCA;
constexpr uint16_t EM_PPC            = 20;

constexpr uint32_t SHT_NULL          = 0;
constexpr uint32_t SHT_PROGBITS      = 1;
constexpr uint32_t SHT_SYMTAB        = 2;
constexpr uint32_t SHT_STRTAB        = 3;
constexpr uint32_t SHT_RELA          = 4;
constexpr uint32_t SHT_NOBITS        = 8;
constexpr uint32_t SHT_RPL_EXPORTS   = 0x80000001;
constexpr uint32_t SHT_RPL_IMPORTS   = 0x80000002;
constexpr uint32_t SHT_RPL_CRCS      = 0x80000003;
constexpr uint32_t SHT_RPL_FILEINFO  = 0x80000004;

constexpr uint32_t SHF_WRITE          = 0x1;
constexpr uint32_t SHF_ALLOC          = 0x2;
constexpr uint32_t SHF_EXECINSTR      = 0x4;
constexpr uint32_t SHF_TLS            = 0x04000000;
constexpr uint32_t SHF_RPL_COMPRESSED = 0x08000000;

constexpr uint32_t FILEINFO_MAGIC    = 0xCAFE0402;

// Where data imports (e.g. MEMAllocFromDefaultHeap, _iob) live in guest memory.
// Each gets its own 4 KiB slot in a runtime-private area, shared by the
// recompiler (baked into code) and the runtime (populates the values).
constexpr uint32_t DATA_IMPORT_BASE   = 0x0E000000;
constexpr uint32_t DATA_IMPORT_STRIDE = 0x1000;

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

struct Section {
    uint32_t index = 0;
    std::string name;
    uint32_t type = 0, flags = 0, addr = 0, offset = 0;
    uint32_t fileSize = 0;   // size as stored in the file (compressed size if compressed)
    uint32_t size = 0;       // size after decompression (== memory size for NOBITS)
    uint32_t link = 0, info = 0, addralign = 0, entsize = 0;
    std::vector<uint8_t> data; // decompressed contents (empty for NOBITS)

    bool compressed() const { return flags & SHF_RPL_COMPRESSED; }
    bool exec() const { return flags & SHF_EXECINSTR; }
    bool alloc() const { return flags & SHF_ALLOC; }
};

struct Symbol {
    std::string name;
    uint32_t value = 0, size = 0;
    uint8_t info = 0, other = 0;
    uint16_t shndx = 0;
    uint8_t type() const { return info & 0xF; }   // STT_*
    uint8_t bind() const { return info >> 4; }    // STB_*
};

struct Relocation {
    uint32_t targetSection;   // section the relocation patches
    uint32_t offset;          // virtual address being patched
    uint32_t type;            // R_PPC_*
    uint32_t symbolIndex;
    int32_t  addend;
};

struct Import {
    std::string library;      // e.g. "coreinit"
    std::string name;         // e.g. "OSReport"
    bool isData = false;      // .dimport_ vs .fimport_
    uint32_t stubAddr = 0;    // address in the import section the game calls/loads
};

struct Export {
    std::string name;
    uint32_t addr = 0;
    bool isData = false;
    bool isTLS = false;
};

struct FileInfo {
    uint32_t magic = 0, textSize = 0, textAlign = 0, dataSize = 0, dataAlign = 0;
    uint32_t loadSize = 0, loadAlign = 0, tempSize = 0, trampAdjust = 0;
    uint32_t sdaBase = 0, sda2Base = 0, stackSize = 0, filenameOffset = 0;
    uint32_t flags = 0, heapSize = 0, tagOffset = 0, minVersion = 0;
    int32_t  compressionLevel = 0;
    uint32_t trampAddition = 0, fileInfoPad = 0, cafeSdkVersion = 0, cafeSdkRevision = 0;
    int16_t  tlsModuleIndex = 0;
    uint16_t tlsAlignShift = 0;
    uint32_t runtimeFileInfoSize = 0;
    std::string filename;            // from the trailing string area if present
    std::map<std::string, std::string> tags;
    bool isRPX() const { return flags & 2; }   // RPL_IS_RPX
};

class Module {
public:
    static Module load(const std::string& path);
    static Module parse(std::vector<uint8_t> bytes);

    uint32_t entry = 0;
    uint16_t elfType = 0;
    uint8_t  abi = 0;
    std::vector<Section> sections;
    std::vector<Symbol> symbols;              // from the first SHT_SYMTAB
    std::vector<Relocation> relocations;
    std::vector<Import> imports;
    std::vector<Export> exports;
    FileInfo fileInfo;
    bool hasFileInfo = false;

    // data import stub address -> runtime slot address (see DATA_IMPORT_BASE)
    std::map<uint32_t, uint32_t> dataImportSlot;
    // S + A for a relocation, with data imports redirected to their slots
    uint32_t relocTarget(const Relocation& r) const;

    const Section* findSection(const std::string& name) const;
    const Section* sectionContaining(uint32_t addr) const;
    // Read a big-endian u32 from loaded memory image; throws if unmapped.
    uint32_t read32(uint32_t addr) const;

    // Ranges a recompiler should translate: every executable, allocated
    // section with data (normally just .text).
    std::vector<const Section*> codeSections() const;

private:
    void parseSections(const std::vector<uint8_t>& f);
    void parseSymbols();
    void parseRelocations();
    void parseImportsExports();
    void parseFileInfo();
};

const char* relocTypeName(uint32_t type);
const char* sectionTypeName(uint32_t type);

} // namespace rpx
