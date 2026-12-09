#include "rpx/rpx.h"
#include <zlib.h>
#include <fstream>
#include <cstring>
#include <algorithm>

namespace rpx {

static uint16_t be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

static void need(const std::vector<uint8_t>& f, uint64_t off, uint64_t len, const char* what) {
    if (off + len > f.size())
        throw Error(std::string("truncated file while reading ") + what);
}

static std::string cstr(const std::vector<uint8_t>& d, uint32_t off) {
    if (off >= d.size()) return {};
    auto end = std::find(d.begin() + off, d.end(), uint8_t(0));
    return std::string(d.begin() + off, end);
}

Module Module::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error("cannot open " + path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    return parse(std::move(bytes));
}

Module Module::parse(std::vector<uint8_t> f) {
    need(f, 0, 0x34, "ELF header");
    if (memcmp(f.data(), "\x7F" "ELF", 4) != 0) throw Error("not an ELF file");
    if (f[4] != 1) throw Error("not ELF32");
    if (f[5] != 2) throw Error("not big-endian");

    Module m;
    m.abi = f[7];
    m.elfType = be16(&f[0x10]);
    if (be16(&f[0x12]) != EM_PPC) throw Error("machine is not PowerPC");
    if (m.elfType != ET_CAFE_RPL) throw Error("ELF type is not 0xFE01 (Cafe RPL/RPX)");
    m.entry = be32(&f[0x18]);

    m.parseSections(f);
    m.parseSymbols();
    m.parseRelocations();
    m.parseImportsExports();
    m.parseFileInfo();
    return m;
}

void Module::parseSections(const std::vector<uint8_t>& f) {
    uint32_t shoff = be32(&f[0x20]);
    uint16_t shentsize = be16(&f[0x2E]);
    uint16_t shnum = be16(&f[0x30]);
    uint16_t shstrndx = be16(&f[0x32]);
    if (shentsize < 0x28) throw Error("bad section header size");
    need(f, shoff, uint64_t(shnum) * shentsize, "section headers");

    sections.resize(shnum);
    for (uint32_t i = 0; i < shnum; i++) {
        const uint8_t* h = &f[shoff + i * shentsize];
        Section& s = sections[i];
        s.index = i;
        s.type = be32(h + 0x04);  s.flags = be32(h + 0x08);
        s.addr = be32(h + 0x0C);  s.offset = be32(h + 0x10);
        s.fileSize = be32(h + 0x14);
        s.link = be32(h + 0x18);  s.info = be32(h + 0x1C);
        s.addralign = be32(h + 0x20); s.entsize = be32(h + 0x24);
        s.size = s.fileSize;
        uint32_t nameOff = be32(h);
        (void)nameOff;

        if (s.type == SHT_NOBITS || s.type == SHT_NULL || s.fileSize == 0) continue;
        need(f, s.offset, s.fileSize, "section data");
        if (s.compressed()) {
            if (s.fileSize < 4) throw Error("compressed section too small");
            uLongf outLen = be32(&f[s.offset]);
            s.data.resize(outLen);
            int rc = uncompress(s.data.data(), &outLen, &f[s.offset + 4], s.fileSize - 4);
            if (rc != Z_OK || outLen != s.data.size())
                throw Error("zlib decompression failed for section " + std::to_string(i));
            s.size = uint32_t(outLen);
        } else {
            s.data.assign(f.begin() + s.offset, f.begin() + s.offset + s.fileSize);
        }
    }
    // Names (the shstrtab itself may be compressed, so resolve after loading data)
    if (shstrndx < shnum) {
        const auto& strtab = sections[shstrndx].data;
        for (uint32_t i = 0; i < shnum; i++)
            sections[i].name = cstr(strtab, be32(&f[shoff + i * shentsize]));
    }
    for (auto& s : sections)
        if (s.type == SHT_NOBITS) s.size = s.fileSize;
}

void Module::parseSymbols() {
    for (auto& s : sections) {
        if (s.type != SHT_SYMTAB) continue;
        if (s.link >= sections.size()) throw Error("symtab has bad string table link");
        const auto& str = sections[s.link].data;
        uint32_t es = s.entsize ? s.entsize : 16;
        for (size_t o = 0; o + 16 <= s.data.size(); o += es) {
            const uint8_t* p = &s.data[o];
            Symbol sym;
            sym.name = cstr(str, be32(p));
            sym.value = be32(p + 4); sym.size = be32(p + 8);
            sym.info = p[12]; sym.other = p[13]; sym.shndx = be16(p + 14);
            symbols.push_back(std::move(sym));
        }
        break; // RPX files have a single symtab
    }
}

void Module::parseRelocations() {
    for (auto& s : sections) {
        if (s.type != SHT_RELA) continue;
        for (size_t o = 0; o + 12 <= s.data.size(); o += 12) {
            const uint8_t* p = &s.data[o];
            uint32_t info = be32(p + 4);
            relocations.push_back({s.info, be32(p), info & 0xFF, info >> 8, int32_t(be32(p + 8))});
        }
    }
}

void Module::parseImportsExports() {
    // Imports: symbols whose section is an SHT_RPL_IMPORTS section.
    // The section begins with {u32 count, u32 signature, char libname[]}.
    for (auto& sym : symbols) {
        if (sym.shndx == 0 || sym.shndx >= sections.size()) continue;
        const Section& s = sections[sym.shndx];
        if (s.type != SHT_RPL_IMPORTS || sym.name.empty() || sym.type() == 3 /*STT_SECTION*/) continue;
        Import imp;
        imp.library = s.data.size() > 8 ? cstr(s.data, 8) : std::string();
        imp.isData = s.name.rfind(".dimport_", 0) == 0;
        if (imp.library.empty()) {
            auto pos = s.name.find("import_");
            if (pos != std::string::npos) imp.library = s.name.substr(pos + 7);
        }
        imp.name = sym.name;
        imp.stubAddr = sym.value;
        imports.push_back(std::move(imp));
    }
    std::vector<uint32_t> dataStubs;
    for (auto& i : imports) if (i.isData) dataStubs.push_back(i.stubAddr);
    std::sort(dataStubs.begin(), dataStubs.end());
    for (size_t k = 0; k < dataStubs.size(); k++)
        dataImportSlot[dataStubs[k]] = DATA_IMPORT_BASE + uint32_t(k) * DATA_IMPORT_STRIDE;
    // Exports: SHT_RPL_EXPORTS = {u32 count, u32 signature, {u32 addr, u32 nameOff}[count], strings}
    for (auto& s : sections) {
        if (s.type != SHT_RPL_EXPORTS || s.data.size() < 8) continue;
        bool data = s.name == ".dexports";
        uint32_t count = be32(&s.data[0]);
        for (uint32_t i = 0; i < count && 8 + i * 8 + 8 <= s.data.size(); i++) {
            const uint8_t* p = &s.data[8 + i * 8];
            uint32_t nameOff = be32(p + 4);
            Export e;
            e.addr = be32(p);
            e.isTLS = nameOff & 0x80000000;
            e.name = cstr(s.data, nameOff & 0x7FFFFFFF);
            e.isData = data;
            exports.push_back(std::move(e));
        }
    }
}

void Module::parseFileInfo() {
    for (auto& s : sections) {
        if (s.type != SHT_RPL_FILEINFO) continue;
        const auto& d = s.data;
        if (d.size() < 0x60) throw Error("fileinfo section too small");
        auto r = [&](size_t o) { return be32(&d[o]); };
        FileInfo& fi = fileInfo;
        fi.magic = r(0x00);
        if (fi.magic != FILEINFO_MAGIC && (fi.magic & 0xFFFF0000) != 0xCAFE0000)
            throw Error("bad fileinfo magic");
        fi.textSize = r(0x04); fi.textAlign = r(0x08); fi.dataSize = r(0x0C);
        fi.dataAlign = r(0x10); fi.loadSize = r(0x14); fi.loadAlign = r(0x18);
        fi.tempSize = r(0x1C); fi.trampAdjust = r(0x20); fi.sdaBase = r(0x24);
        fi.sda2Base = r(0x28); fi.stackSize = r(0x2C); fi.filenameOffset = r(0x30);
        fi.flags = r(0x34); fi.heapSize = r(0x38); fi.tagOffset = r(0x3C);
        fi.minVersion = r(0x40); fi.compressionLevel = int32_t(r(0x44));
        fi.trampAddition = r(0x48); fi.fileInfoPad = r(0x4C);
        fi.cafeSdkVersion = r(0x50); fi.cafeSdkRevision = r(0x54);
        fi.tlsModuleIndex = int16_t(be16(&d[0x58])); fi.tlsAlignShift = be16(&d[0x5A]);
        fi.runtimeFileInfoSize = r(0x5C);
        if (fi.filenameOffset && fi.filenameOffset < d.size())
            fi.filename = cstr(d, fi.filenameOffset);
        // Tags: sequence of "key\0value\0" pairs, terminated by an empty key
        if (fi.tagOffset && fi.tagOffset < d.size()) {
            uint32_t o = fi.tagOffset;
            while (o < d.size()) {
                std::string k = cstr(d, o); if (k.empty()) break; o += uint32_t(k.size()) + 1;
                std::string v = cstr(d, o); o += uint32_t(v.size()) + 1;
                fi.tags[k] = v;
            }
        }
        hasFileInfo = true;
        break;
    }
}

uint32_t Module::relocTarget(const Relocation& r) const {
    uint32_t s = r.symbolIndex < symbols.size() ? symbols[r.symbolIndex].value : 0;
    auto it = dataImportSlot.find(s);
    if (it != dataImportSlot.end()) s = it->second;
    return s + uint32_t(r.addend);
}

const Section* Module::findSection(const std::string& name) const {
    for (auto& s : sections) if (s.name == name) return &s;
    return nullptr;
}

const Section* Module::sectionContaining(uint32_t addr) const {
    for (auto& s : sections)
        if (s.alloc() && s.size && addr >= s.addr && addr - s.addr < s.size) return &s;
    return nullptr;
}

uint32_t Module::read32(uint32_t addr) const {
    const Section* s = sectionContaining(addr);
    if (!s || s->data.empty() || addr - s->addr + 4 > s->data.size())
        throw Error("read32: unmapped address");
    return be32(&s->data[addr - s->addr]);
}

std::vector<const Section*> Module::codeSections() const {
    std::vector<const Section*> out;
    for (auto& s : sections)
        if (s.exec() && s.alloc() && s.type == SHT_PROGBITS && !s.data.empty()) out.push_back(&s);
    return out;
}

const char* relocTypeName(uint32_t t) {
    switch (t) {
    case 0: return "R_PPC_NONE"; case 1: return "R_PPC_ADDR32"; case 2: return "R_PPC_ADDR24";
    case 3: return "R_PPC_ADDR16"; case 4: return "R_PPC_ADDR16_LO"; case 5: return "R_PPC_ADDR16_HI";
    case 6: return "R_PPC_ADDR16_HA"; case 7: return "R_PPC_ADDR14"; case 10: return "R_PPC_REL24";
    case 11: return "R_PPC_REL14"; case 26: return "R_PPC_REL32"; case 67: return "R_PPC_TLS"; case 68: return "R_PPC_DTPMOD32";
    case 78: return "R_PPC_DTPREL32"; case 109: return "R_PPC_EMB_SDA21";
    case 116: return "R_PPC_EMB_RELSDA"; case 201: return "R_PPC_GHS_REL16_HA";
    case 202: return "R_PPC_GHS_REL16_HI"; case 203: return "R_PPC_GHS_REL16_LO";
    default: return "R_PPC_?";
    }
}

const char* sectionTypeName(uint32_t t) {
    switch (t) {
    case SHT_NULL: return "NULL"; case SHT_PROGBITS: return "PROGBITS"; case SHT_SYMTAB: return "SYMTAB";
    case SHT_STRTAB: return "STRTAB"; case SHT_RELA: return "RELA"; case SHT_NOBITS: return "NOBITS";
    case SHT_RPL_EXPORTS: return "RPL_EXPORTS"; case SHT_RPL_IMPORTS: return "RPL_IMPORTS";
    case SHT_RPL_CRCS: return "RPL_CRCS"; case SHT_RPL_FILEINFO: return "RPL_FILEINFO";
    default: return "?";
    }
}

} // namespace rpx
