#include <unordered_set>
#include <map>
// cafe-recomp <file.rpx> <out-dir> [hooks.txt] [--patch <pack dir>]... [--preset <pack/category>=<preset>]... [--var <$name>=<value>]...
// hooks.txt lists guest function addresses (hex, one per line, '#' comments) that get a runtime entry hook.
// --mods adds the code patches of the enabled mods in a mods folder (see addModPatches).
// --patch applies a Cemu-style code patch pack (rules.txt + patch_*.asm, e.g. FPS++) from the user's own disk.
#include "codegen.h"
#include "patches.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

void readHooks(const char* path, recomp::CodegenOptions& co) {
    std::ifstream hf(path);
    if (!hf) throw std::runtime_error(std::string("cannot open hooks file ") + path);
    std::string line;
    while (std::getline(hf, line)) {
        line = line.substr(0, line.find('#'));
        std::istringstream ls(line);
        std::string tok;
        if (ls >> tok) co.entryHooks.insert(uint32_t(strtoul(tok.c_str(), nullptr, 16)));
    }
    printf("entry hooks      : %zu\n", co.entryHooks.size());
}

bool splitEq(const std::string& s, std::string& k, std::string& v) {
    auto e = s.find('=');
    if (e == std::string::npos) return false;
    k = s.substr(0, e); v = s.substr(e + 1);
    return true;
}

// Apply patch writes that land in .text to the module itself, and drop relocations under them, so analysis and
// code generation both see the patched instructions (Cemu applies patches after relocation, so patches win).
// Writes outside .text are returned for the runtime to apply at startup.
std::vector<recomp::CodegenOptions::MemoryWrite> applyTextWrites(rpx::Module& m, const recomp::PatchResult& pr,
                                                                std::unordered_set<uint32_t>& patchedCode) {
    std::vector<recomp::CodegenOptions::MemoryWrite> rest;
    rpx::Section* text = nullptr;
    for (auto& s : m.sections) if (s.name == ".text" && s.exec()) text = &s;
    if (!text) throw std::runtime_error("no .text section");
    size_t codeWrites = 0, droppedRelocs = 0;
    for (auto& w : pr.writes) {
        uint32_t a = w.address, n = uint32_t(w.bytes.size());
        if (a >= text->addr && a + n <= text->addr + text->size) {
            std::copy(w.bytes.begin(), w.bytes.end(), text->data.begin() + (a - text->addr));
            uint32_t lo = a & ~3u, hi = (a + n + 3) & ~3u;
            for (uint32_t i = lo; i < hi; i += 4) patchedCode.insert(i);
            auto before = m.relocations.size();
            m.relocations.erase(std::remove_if(m.relocations.begin(), m.relocations.end(),
                [&](const rpx::Relocation& r) { return r.offset >= lo && r.offset < hi; }), m.relocations.end());
            droppedRelocs += before - m.relocations.size();
            codeWrites++;
        } else {
            rest.push_back({a, w.bytes});
        }
    }
    printf("patched code     : %zu writes (%zu relocations replaced)\n", codeWrites, droppedRelocs);
    printf("patched data     : %zu writes\n", rest.size());
    return rest;
}

} // namespace

// --mods <folder> [--settings <settings.ini>]: every enabled mod in the folder that has code patches (*.asm or
// patches.txt) is applied like --patch, with the graphic pack presets chosen in the game's Mods menu. Without a
// settings file, every mod with code patches is used with its default presets.
void addModPatches(const std::string& modsDir, const std::string& settingsPath, recomp::PatchOptions& po) {
    namespace fs = std::filesystem;
    auto trim = [](std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    };
    struct Mod { std::string folder; bool on = true; std::map<std::string, std::string> presets; };
    std::vector<Mod> mods;
    bool haveSettings = false;
    if (!settingsPath.empty()) {
        std::ifstream in(settingsPath);
        std::string line, section;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line.front() == '[' && line.back() == ']') { section = trim(line.substr(1, line.size() - 2)); continue; }
            if (section != "mods" || line.rfind("mod", 0) != 0) continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string raw = trim(line.substr(eq + 1));
            size_t bar = raw.find('|');
            if (bar == std::string::npos) continue;
            Mod m;
            std::string state = trim(raw.substr(0, bar));
            m.on = !(state == "off" || state == "false" || state == "0");
            m.folder = trim(raw.substr(bar + 1));
            if (size_t bar2 = m.folder.find('|'); bar2 != std::string::npos) {
                std::stringstream ps(m.folder.substr(bar2 + 1));
                m.folder = trim(m.folder.substr(0, bar2));
                std::string item;
                while (std::getline(ps, item, ';')) {
                    size_t e2 = item.find('=');
                    if (e2 != std::string::npos) m.presets[trim(item.substr(0, e2))] = trim(item.substr(e2 + 1));
                }
            }
            mods.push_back(m);
            haveSettings = true;
        }
        if (!haveSettings) printf("mods: no [mods] list in %s, using every mod with code patches\n", settingsPath.c_str());
    }
    std::error_code ec;
    if (!haveSettings)
        for (auto& e : fs::directory_iterator(modsDir, ec)) if (e.is_directory(ec)) mods.push_back({e.path().filename().string(), true, {}});
    for (auto& m : mods) {
        const fs::path dir = fs::path(modsDir) / m.folder;
        bool hasPatches = false;
        for (auto& e : fs::directory_iterator(dir, ec)) {
            std::string ext = e.path().extension().string();
            for (auto& c : ext) c = (char)tolower((unsigned char)c);
            if (ext == ".asm" || e.path().filename() == "patches.txt") hasPatches = true;
        }
        if (!hasPatches) continue;
        if (!m.on) { printf("mods: %s is off, its code patches are skipped\n", m.folder.c_str()); continue; }
        printf("mods: code patches from %s\n", m.folder.c_str());
        po.packDirs.push_back(dir.string());
        for (auto& [cat, name] : m.presets) po.presetChoice[m.folder + "/" + cat] = name;
    }
}

int main(int argc, char** argv) {
    std::vector<std::string> pos;
    recomp::PatchOptions po;
    std::string modsDir, settingsPath;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i], k, v;
        if ((a == "--patch" || a == "--preset" || a == "--var" || a == "--mods" || a == "--settings") && i + 1 >= argc) { fprintf(stderr, "%s needs a value\n", a.c_str()); return 2; }
        if (a == "--patch") po.packDirs.push_back(argv[++i]);
        else if (a == "--mods") modsDir = argv[++i];
        else if (a == "--settings") settingsPath = argv[++i];
        else if (a == "--preset") { if (!splitEq(argv[++i], k, v)) { fprintf(stderr, "--preset wants pack/category=preset\n"); return 2; } po.presetChoice[k] = v; }
        else if (a == "--var") { if (!splitEq(argv[++i], k, v)) { fprintf(stderr, "--var wants $name=value\n"); return 2; } po.varOverrides[k] = strtod(v.c_str(), nullptr); }
        else pos.push_back(a);
    }
    if (!modsDir.empty()) addModPatches(modsDir, settingsPath, po);
    if (pos.size() < 2) {
        fprintf(stderr, "usage: cafe-recomp <file.rpx> <out-dir> [hooks.txt] [--patch <pack dir>]... "
                        "[--preset <pack/category>=<preset>]... [--var <$name>=<value>]... [--mods <mods folder> [--settings <settings.ini>]]\n");
        return 2;
    }
    try {
        auto m = rpx::Module::load(pos[0]);
        recomp::CodegenOptions co;
        co.outDir = pos[1];
        if (getenv("PER_FILE")) co.instructionsPerFile = strtoul(getenv("PER_FILE"), nullptr, 10);
        if (pos.size() >= 3) readHooks(pos[2].c_str(), co);

        recomp::AnalyseOptions ao;
        ao.maxIterations = 200;

        recomp::PatchResult pr;
        if (!po.packDirs.empty()) {
            bool ok = recomp::loadPatches(po, pr);
            for (auto& l : pr.log) printf("  %s\n", l.c_str());
            for (auto& e : pr.errors) fprintf(stderr, "patch error: %s\n", e.c_str());
            if (!ok || !pr.errors.empty()) throw std::runtime_error("code patches failed; nothing was generated");
            co.memoryWrites = applyTextWrites(m, pr, co.patchedCode);
            for (auto& d : po.packDirs) {
                std::filesystem::path n = std::filesystem::path(d).lexically_normal();
                co.patchPacks.push_back((n.has_filename() ? n.filename() : n.parent_path().filename()).string());
            }
            // the game is split into separate functions where cave code jumps back into it
            ao.extraFunctions = pr.resumePoints;
            co.resumePoints = pr.resumePoints;
            for (auto& [addr, name] : pr.imports) {
                auto dot = name.find('.');
                co.patchImports.push_back({addr, name.substr(0, dot), dot == std::string::npos ? "" : name.substr(dot + 1)});
            }
            if (!pr.cave.empty()) {
                // translate the cave like any other code: a one-section module at kCaveBase, seeded from its code labels
                rpx::Module cm;
                rpx::Section cs;
                cs.name = ".text";
                cs.type = 1; // SHT_PROGBITS
                cs.flags = 0x6; // SHF_ALLOC | SHF_EXECINSTR
                cs.addr = recomp::kCaveBase;
                cs.size = uint32_t(pr.cave.size());
                cs.data = pr.cave;
                cm.sections.push_back(cs);
                cm.entry = pr.caveCodeLabels.empty() ? recomp::kCaveBase : pr.caveCodeLabels.front();
                recomp::AnalyseOptions cao;
                cao.extraFunctions = pr.caveCodeLabels;
                cao.seedGaps = false;   // the cave mixes code and variables
                cao.seedEntry = false;
                cao.maxIterations = 50;
                auto CA = recomp::analyse(cm, cao);
                co.caveBase = recomp::kCaveBase;
                co.caveBytes = pr.cave;
                co.caveFunctions = CA.functions;
                // the runtime also writes the cave image into memory (its variables are read and written there)
                co.memoryWrites.push_back({recomp::kCaveBase, pr.cave});
                printf("code cave        : %zu bytes, %zu functions\n", pr.cave.size(), CA.functions.size());
            }
            printf("resume points    : %zu\n", pr.resumePoints.size());
            printf("patch imports    : %zu\n", co.patchImports.size());
        }

        auto A = recomp::analyse(m, ao);
        printf("analysis: %zu functions, %zu jump tables\n", A.functions.size(), A.jumpTables.size());
        auto st = recomp::generate(m, A, co);
        printf("functions        : %zu\n", st.functions);
        printf("instructions     : %zu\n", st.instructions);
        printf("files            : %zu\n", st.files);
        printf("import calls     : %zu\n", st.importCalls);
        printf("indirect calls   : %zu\n", st.indirectCalls);
        printf("tail calls       : %zu\n", st.tailCalls);
        printf("switch tables    : %zu\n", st.switchTables);
        printf("fall-throughs    : %zu\n", st.fallthroughs);
        printf("spin-loop hints  : %zu\n", st.spinHints);
        printf("unresolved direct: %zu\n", st.unresolvedBranches);
        size_t unsup = 0;
        for (auto& [k, v] : st.unsupported) unsup += v;
        printf("unsupported      : %zu\n", unsup);
        for (auto& [k, v] : st.unsupported) printf("    %-12s %zu\n", k.c_str(), v);
    } catch (const std::exception& e) { fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
