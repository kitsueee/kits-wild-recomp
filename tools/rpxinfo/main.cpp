// rpxinfo: inspect a Wii U RPX/RPL and export what the recompiler and the
// HLE library work need. Usage:
//   rpxinfo <file.rpx>                     summary
//   rpxinfo <file.rpx> --sections          section table
//   rpxinfo <file.rpx> --imports           every imported function/data, by library
//   rpxinfo <file.rpx> --relocs            relocation type histogram
//   rpxinfo <file.rpx> --dump-code <dir>   write each code section as a flat .bin
//   rpxinfo <file.rpx> --report <out.txt>  everything above, to a file you can send back
#include "rpx/rpx.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <filesystem>

using namespace rpx;

static void summary(const Module& m, FILE* o) {
    fprintf(o, "== Summary ==\n");
    fprintf(o, "ELF type      : 0x%04X  ABI: 0x%02X\n", m.elfType, m.abi);
    fprintf(o, "Entry point   : 0x%08X\n", m.entry);
    fprintf(o, "Sections      : %zu\n", m.sections.size());
    fprintf(o, "Symbols       : %zu\n", m.symbols.size());
    fprintf(o, "Relocations   : %zu\n", m.relocations.size());
    fprintf(o, "Imports       : %zu\n", m.imports.size());
    fprintf(o, "Exports       : %zu\n", m.exports.size());
    uint64_t code = 0;
    for (auto* s : m.codeSections()) code += s->size;
    fprintf(o, "Code bytes    : %llu (%llu instructions)\n",
            (unsigned long long)code, (unsigned long long)(code / 4));
    if (m.hasFileInfo) {
        auto& fi = m.fileInfo;
        fprintf(o, "Kind          : %s\n", fi.isRPX() ? "RPX (executable)" : "RPL (library)");
        fprintf(o, "Text/Data/Load: 0x%X / 0x%X / 0x%X\n", fi.textSize, fi.dataSize, fi.loadSize);
        fprintf(o, "SDA / SDA2    : 0x%08X / 0x%08X\n", fi.sdaBase, fi.sda2Base);
        fprintf(o, "Stack / Heap  : 0x%X / 0x%X\n", fi.stackSize, fi.heapSize);
        fprintf(o, "SDK           : %u rev %u, min OS 0x%X\n", fi.cafeSdkVersion, fi.cafeSdkRevision, fi.minVersion);
        if (!fi.filename.empty()) fprintf(o, "Filename      : %s\n", fi.filename.c_str());
        for (auto& [k, v] : fi.tags) fprintf(o, "Tag           : %s = %s\n", k.c_str(), v.c_str());
    }
    std::map<std::string, std::pair<int,int>> libs;
    for (auto& i : m.imports) (i.isData ? libs[i.library].second : libs[i.library].first)++;
    fprintf(o, "\n== Imported libraries (functions / data) ==\n");
    for (auto& [lib, c] : libs) fprintf(o, "  %-20s %5d / %d\n", lib.c_str(), c.first, c.second);
}

static void sectionsTable(const Module& m, FILE* o) {
    fprintf(o, "\n== Sections ==\n");
    fprintf(o, "  #  %-24s %-13s %-8s %-10s %-10s %s\n", "name", "type", "flags", "addr", "size", "notes");
    for (auto& s : m.sections) {
        char fl[8] = "---"; if (s.flags & SHF_WRITE) fl[0]='W'; if (s.flags & SHF_ALLOC) fl[1]='A'; if (s.flags & SHF_EXECINSTR) fl[2]='X';
        fprintf(o, "%3u  %-24s %-13s %-8s 0x%08X 0x%08X %s%s\n", s.index, s.name.c_str(),
                sectionTypeName(s.type), fl, s.addr, s.size,
                s.compressed() ? "zlib " : "", (s.flags & SHF_TLS) ? "TLS" : "");
    }
}

static void importsList(const Module& m, FILE* o) {
    fprintf(o, "\n== Imports ==\n");
    std::map<std::string, std::set<std::string>> byLib;
    for (auto& i : m.imports) byLib[i.library].insert(std::string(i.isData ? "[data] " : "") + i.name);
    for (auto& [lib, names] : byLib) {
        fprintf(o, "%s (%zu)\n", lib.c_str(), names.size());
        for (auto& n : names) fprintf(o, "    %s\n", n.c_str());
    }
}

static void relocHist(const Module& m, FILE* o) {
    fprintf(o, "\n== Relocation types ==\n");
    std::map<uint32_t, size_t> h;
    for (auto& r : m.relocations) h[r.type]++;
    for (auto& [t, n] : h) fprintf(o, "  %-22s (%3u) %zu\n", relocTypeName(t), t, n);
}

static int dumpCode(const Module& m, const std::string& dir) {
    std::filesystem::create_directories(dir);
    for (auto* s : m.codeSections()) {
        char name[64]; snprintf(name, sizeof name, "%08X_%s.bin", s->addr, s->name.c_str() + (s->name[0]=='.'));
        auto path = std::filesystem::path(dir) / name;
        std::ofstream(path, std::ios::binary).write((const char*)s->data.data(), s->data.size());
        printf("wrote %s (%u bytes)\n", path.string().c_str(), s->size);
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: rpxinfo <file.rpx> [--sections|--imports|--relocs|--dump-code DIR|--report FILE]\n");
        return 2;
    }
    try {
        Module m = Module::load(argv[1]);
        if (argc == 2) { summary(m, stdout); return 0; }
        std::string opt = argv[2];
        if (opt == "--sections") sectionsTable(m, stdout);
        else if (opt == "--imports") importsList(m, stdout);
        else if (opt == "--relocs") relocHist(m, stdout);
        else if (opt == "--dump-code" && argc > 3) return dumpCode(m, argv[3]);
        else if (opt == "--dump-relocs" && argc > 3) {
            // Binary records of 4 big-endian u32: patched address, type, resolved target (S+A), symbol section index
            std::ofstream out(argv[3], std::ios::binary);
            auto put = [&](uint32_t v) { uint8_t b[4] = {uint8_t(v>>24),uint8_t(v>>16),uint8_t(v>>8),uint8_t(v)}; out.write((char*)b, 4); };
            for (auto& r : m.relocations) {
                const Symbol* s = r.symbolIndex < m.symbols.size() ? &m.symbols[r.symbolIndex] : nullptr;
                put(r.offset); put(r.type); put((s ? s->value : 0) + uint32_t(r.addend)); put(s ? s->shndx : 0);
            }
            printf("wrote %zu relocations to %s\n", m.relocations.size(), argv[3]);
        }
        else if (opt == "--report" && argc > 3) {
            FILE* o = fopen(argv[3], "w");
            if (!o) { fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
            summary(m, o); sectionsTable(m, o); relocHist(m, o); importsList(m, o);
            fclose(o); printf("report written to %s\n", argv[3]);
        } else { fprintf(stderr, "unknown option %s\n", opt.c_str()); return 2; }
    } catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
