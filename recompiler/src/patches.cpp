// Cemu-style code patches for the recompiler (see patches.h).
//
// Supported, as used by graphic packs such as FPS++:
//   rules.txt   [Definition], [Default] ($var = value), [Preset] (name, category, default, condition, $var lines)
//   patch files [GroupName] sections with moduleMatches = 0x...; then
//               .origin = codecave            following lines go into the code cave
//               .origin = 0xADDR              following lines go to that address
//               0xADDR = <instruction|data>   one patched word/item at that address
//               0xADDR = label:               a label at that address (e.g. a place to branch back to)
//               label:                        a label at the current position
//               name = expression             a named constant (e.g. a game function's address)
//               anything else                 an instruction or data directive at the current position
//   expressions: labels, constants, $preset variables, import.<lib>.<func>, @ha/@h/@l suffixes and ha()/hi()/lo().
// The assembler is Cemu's (MPL-2.0); this reader is botw-recomp's own.
#include "patches.h"

#include "Cemu/PPCAssembler/ppcAssembler.h"
#include "Cemu/ExpressionParser/ExpressionParser.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace recomp {

namespace {

std::string trim(std::string s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}
std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string stripComment(const std::string& line) {
    // ';' starts a comment; '#' too, when it isn't part of a value
    size_t p = line.find(';');
    std::string s = p == std::string::npos ? line : line.substr(0, p);
    size_t h = s.find('#');
    if (h != std::string::npos) s = s.substr(0, h);
    return s;
}
std::vector<std::string> readLines(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<std::string> out;
    std::string line;
    while (std::getline(f, line)) out.push_back(line);
    return out;
}
bool isIdentStart(char c) { return isalpha((unsigned char)c) || c == '_' || c == '$'; }
bool isIdent(const std::string& s) {
    if (s.empty() || !isIdentStart(s[0])) return false;
    for (char c : s) if (!isalnum((unsigned char)c) && c != '_' && c != '$' && c != '.' && c != '@') return false;
    return true;
}

// ------------------------------------------------------------------ rules.txt presets
struct Preset { std::string name, category, condition; bool isDefault = false; std::map<std::string, double> vars; };

// The expression parser takes plain function pointers, so lookups go through these (single-threaded tool).
const std::map<std::string, double>* s_simpleVars = nullptr;
double simpleConstant(std::string_view name) {
    auto it = s_simpleVars->find(std::string(name));
    return it == s_simpleVars->end() ? 0.0 : it->second;
}
double evalSimple(const std::string& expr, const std::map<std::string, double>& vars) {
    TExpressionParser<double> ep;
    s_simpleVars = &vars;
    ep.AddConstantCallback(simpleConstant);
    return ep.Evaluate(expr);
}

// resolver state for patch expressions
struct Resolver {
    std::map<std::string, double>* vars = nullptr;
    std::map<std::string, double>* symbols = nullptr;
    std::map<std::string, uint32_t>* importAddr = nullptr;
    PatchResult* out = nullptr;
    std::string unresolved;
};
Resolver s_res;
double resolveConstant(std::string_view sv) {
    std::string name(sv);
    if (!name.empty() && name[0] == '$') {
        auto it = s_res.vars->find(name);
        if (it != s_res.vars->end()) return it->second;
        s_res.unresolved = name;
        return 0.0;
    }
    if (lower(name).rfind("import.", 0) == 0) {
        std::string imp = name.substr(7);
        auto it = s_res.importAddr->find(imp);
        if (it == s_res.importAddr->end()) {
            uint32_t a = kPatchImportBase + (uint32_t)s_res.importAddr->size() * 4;
            it = s_res.importAddr->emplace(imp, a).first;
            s_res.out->imports[a] = imp;
        }
        return it->second;
    }
    auto it = s_res.symbols->find(name);
    if (it != s_res.symbols->end()) return it->second;
    s_res.unresolved = name;
    return 0.0;
}
double resolveFunction(std::string_view fn, double v) {
    std::string f = lower(std::string(fn));
    if (f == "ha" || f == "ha16") return TExpressionParser<double>::ExpressionFuncHA(v);
    if (f == "hi" || f == "hi16") return TExpressionParser<double>::ExpressionFuncHI(v);
    if (f == "lo" || f == "lo16") return TExpressionParser<double>::ExpressionFuncLO(v);
    s_res.unresolved = f + "()";
    return 0.0;
}

void readPresets(const fs::path& rules, const std::string& packName, const PatchOptions& opt,
                 std::map<std::string, double>& vars, PatchResult& out) {
    std::vector<Preset> presets;
    std::string section;
    Preset* cur = nullptr;
    for (auto& raw : readLines(rules)) {
        std::string line = trim(stripComment(raw));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = lower(trim(line.substr(1, line.size() - 2)));
            cur = nullptr;
            if (section == "preset") { presets.emplace_back(); cur = &presets.back(); }
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
        std::string keyName = key.substr(0, key.find(':'));   // "$var:int" -> "$var"
        if (section == "default" && !keyName.empty() && keyName[0] == '$') {
            try { vars[keyName] = evalSimple(val, vars); } catch (...) {}
        } else if (section == "preset" && cur) {
            std::string lk = lower(keyName);
            if (lk == "name") cur->name = val;
            else if (lk == "category") cur->category = val;
            else if (lk == "default") cur->isDefault = val == "1" || lower(val) == "true";
            else if (lk == "condition") cur->condition = val;
            else if (!keyName.empty() && keyName[0] == '$') {
                try { cur->vars[keyName] = evalSimple(val, vars); } catch (...) {}
            }
        }
    }
    // pick one preset per category: the user's choice, else the default, else the first whose condition holds
    std::vector<std::string> categories;
    for (auto& p : presets) if (std::find(categories.begin(), categories.end(), p.category) == categories.end()) categories.push_back(p.category);
    for (int pass = 0; pass < 2; pass++) {   // twice, so conditions that depend on other categories settle
        for (auto& cat : categories) {
            auto visible = [&](const Preset& p) {
                if (p.category != cat) return false;
                if (p.condition.empty()) return true;
                try { return evalSimple(p.condition, vars) != 0.0; } catch (...) { return true; }
            };
            const Preset* pick = nullptr;
            auto choice = opt.presetChoice.find(packName + "/" + cat);
            if (choice != opt.presetChoice.end())
                for (auto& p : presets) if (visible(p) && p.name == choice->second) { pick = &p; break; }
            if (!pick) for (auto& p : presets) if (visible(p) && p.isDefault) { pick = &p; break; }
            if (!pick) for (auto& p : presets) if (visible(p)) { pick = &p; break; }
            if (!pick) continue;
            for (auto& [k, v] : pick->vars) vars[k] = v;
            if (pass == 1) out.log.push_back(packName + ": " + (cat.empty() ? std::string("preset") : cat) + " = " + pick->name);
        }
    }
    for (auto& [k, v] : opt.varOverrides) vars[k] = v;
}

// ------------------------------------------------------------------ patch files
struct Item {
    uint32_t address = 0;          // where it ends up
    std::vector<uint8_t> bytes;    // assembled, relocations still to apply
    std::vector<PPCAssemblerReloc> relocs;
    bool inCave = false;
    std::string where;             // file:line for messages
};

struct Group {
    std::string name;
    std::vector<uint32_t> modules;
    std::vector<std::pair<std::string, std::string>> lines;   // (where, text)
};

std::vector<Group> readPatchFile(const fs::path& p, PatchResult& out) {
    std::vector<Group> groups;
    int n = 0;
    for (auto& raw : readLines(p)) {
        n++;
        std::string line = trim(stripComment(raw));
        if (line.empty()) continue;
        std::string where = p.filename().string() + ":" + std::to_string(n);
        if (line.front() == '[' && line.back() == ']') {
            groups.push_back({trim(line.substr(1, line.size() - 2)), {}, {}});
            continue;
        }
        if (groups.empty()) { out.errors.push_back(where + ": text before the first [group]"); continue; }
        std::string l = lower(line);
        if (l.rfind("modulematches", 0) == 0) {
            std::string list = line.substr(line.find('=') + 1);
            std::stringstream ss(list);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                tok = trim(tok);
                if (!tok.empty()) groups.back().modules.push_back((uint32_t)strtoul(tok.c_str(), nullptr, 0));
            }
            continue;
        }
        groups.back().lines.push_back({where, line});
    }
    return groups;
}

} // namespace

bool loadPatches(const PatchOptions& opt, PatchResult& out) {
    std::map<std::string, double> symbols;    // labels and named constants
    std::vector<std::pair<std::string, std::string>> namedExprs;   // name = expression (resolved later)
    std::vector<Item> items;
    std::map<std::string, uint32_t> importAddr;
    std::set<std::string> branchTargets;      // label names used by branches (code entry points)
    std::map<std::string, double> vars;
    uint32_t caveEnd = 0;
    std::vector<uint32_t> pendingCaveLabels;   // cave labels waiting for the next item
    std::set<uint32_t> caveCode;               // cave labels followed by an instruction

    for (auto& packDir : opt.packDirs) {
        fs::path dir(packDir);
        fs::path norm = dir.lexically_normal();
        const std::string packName = (norm.has_filename() ? norm.filename() : norm.parent_path().filename()).string();
        std::map<std::string, double> packVars;
        if (fs::exists(dir / "rules.txt")) readPresets(dir / "rules.txt", packName, opt, packVars, out);
        for (auto& [k, v] : packVars) vars[k] = v;

        std::vector<fs::path> files;
        for (auto& e : fs::directory_iterator(dir)) {
            std::string fn = lower(e.path().filename().string());
            if (e.is_regular_file() && ((fn.rfind("patch_", 0) == 0 && e.path().extension() == ".asm") || fn == "patches.txt"))
                files.push_back(e.path());
        }
        std::sort(files.begin(), files.end());
        for (auto& file : files) {
            for (auto& g : readPatchFile(file, out)) {
                if (std::find(g.modules.begin(), g.modules.end(), kBotwV208Module) == g.modules.end()) {
                    out.log.push_back(packName + ": skipping [" + g.name + "] (made for another game version)");
                    continue;
                }
                out.log.push_back(packName + ": [" + g.name + "]");
                bool inCave = false;
                uint32_t cursor = 0;
                for (auto& [where, text] : g.lines) {
                    std::string body = text;
                    uint32_t at = 0;
                    bool fixed = false;
                    // "0xADDR = ..." (but not "name = ...")
                    size_t eq = text.find('=');
                    if (eq != std::string::npos) {
                        std::string lhs = trim(text.substr(0, eq));
                        std::string rhs = trim(text.substr(eq + 1));
                        std::string llhs = lower(lhs);
                        if (llhs == ".origin") {
                            if (lower(rhs) == "codecave") { inCave = true; cursor = kCaveBase + caveEnd; }
                            else { inCave = false; cursor = (uint32_t)strtoul(rhs.c_str(), nullptr, 0); }
                            continue;
                        }
                        if (lhs.size() > 2 && lhs[0] == '0' && (lhs[1] == 'x' || lhs[1] == 'X')) {
                            at = (uint32_t)strtoul(lhs.c_str(), nullptr, 16);
                            fixed = true;
                            body = rhs;
                        } else if (isIdent(lhs) && lhs[0] != '.' && rhs.find(',') == std::string::npos &&
                                   lhs.find(' ') == std::string::npos) {
                            namedExprs.push_back({lhs, rhs});   // named constant
                            continue;
                        }
                    }
                    const uint32_t addr = fixed ? at : cursor;
                    // label?
                    if (!body.empty() && body.back() == ':' && isIdent(body.substr(0, body.size() - 1))) {
                        std::string name = body.substr(0, body.size() - 1);
                        symbols[name] = addr;
                        // a label at a game code address: a place cave code may jump back to
                        if (fixed && addr >= 0x02000000 && addr < 0x10000000) out.resumePoints.push_back(addr);
                        if (!fixed && inCave) pendingCaveLabels.push_back(addr);
                        continue;
                    }
                    if (!fixed && !inCave && cursor == 0) { out.errors.push_back(where + ": code outside a code cave or address"); continue; }
                    PPCAssemblerInOut ctx{};
                    ctx.virtualAddress = addr;
                    if (!ppcAssembler_assembleSingleInstruction(body.c_str(), &ctx)) {
                        out.errors.push_back(where + ": " + ctx.errorMsg + "  (" + body + ")");
                        continue;
                    }
                    // labels right before this item are code entry points if it is an instruction, data if a directive
                    if (!fixed && inCave && !pendingCaveLabels.empty()) {
                        if (body[0] != '.') for (uint32_t a : pendingCaveLabels) caveCode.insert(a);
                        pendingCaveLabels.clear();
                    }
                    Item it;
                    it.address = ctx.virtualAddressAligned ? ctx.virtualAddressAligned : addr;
                    it.bytes.assign(ctx.outputData.begin(), ctx.outputData.end());
                    it.relocs = ctx.list_relocs;
                    it.inCave = !fixed && inCave;
                    it.where = where;
                    // remember labels used by branches: those are code entry points in the cave
                    std::string lb = lower(body);
                    if (lb[0] == 'b') {
                        size_t sp = body.find_first_of(" \t");
                        if (sp != std::string::npos) {
                            std::string target = trim(body.substr(sp));
                            size_t comma = target.find_last_of(',');
                            if (comma != std::string::npos) target = trim(target.substr(comma + 1));
                            if (isIdent(target)) branchTargets.insert(target);
                        }
                    }
                    if (!fixed) {
                        cursor = it.address + (uint32_t)it.bytes.size();
                        if (inCave) caveEnd = std::max(caveEnd, cursor - kCaveBase);
                    }
                    items.push_back(std::move(it));
                }
            }
        }
    }
    if (caveEnd > kCaveMaxSize) { out.errors.push_back("code cave too large"); return false; }

    // ---- resolve: named constants (may refer to labels and each other), then relocations
    s_res.vars = &vars;
    s_res.symbols = &symbols;
    s_res.importAddr = &importAddr;
    s_res.out = &out;
    std::string& unresolvedName = s_res.unresolved;
    auto eval = [&](const std::string& expr, double& result) -> bool {
        TExpressionParser<double> ep;
        ep.AddConstantCallback(resolveConstant);
        ep.SetFunctionCallback(resolveFunction);
        unresolvedName.clear();
        try { result = ep.Evaluate(expr); } catch (const std::exception& e) { unresolvedName = std::string("syntax: ") + e.what(); return false; }
        return unresolvedName.empty();
    };
    for (int pass = 0; pass < 8; pass++) {
        bool progress = false;
        for (auto& [name, expr] : namedExprs) {
            if (symbols.count(name)) continue;
            double v;
            if (eval(expr, v)) { symbols[name] = v; progress = true; }
        }
        if (!progress) break;
    }
    for (auto& [name, expr] : namedExprs)
        if (!symbols.count(name)) { double v; eval(expr, v); out.errors.push_back("cannot resolve " + name + " = " + expr + " (" + unresolvedName + ")"); }

    auto be32 = [](uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
    auto put32 = [](uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); };
    for (auto& it : items) {
        for (auto& r : it.relocs) {
            double v;
            if (!eval(r.m_expression, v)) { out.errors.push_back(it.where + ": cannot resolve '" + r.m_expression + "' (" + unresolvedName + ")"); continue; }
            uint8_t* p = it.bytes.data() + r.m_byteOffset;
            switch (r.m_relocType) {
            case PPCASM_RELOC::FLOAT: { float f = (float)v; uint32_t b; memcpy(&b, &f, 4); put32(p, b); break; }
            case PPCASM_RELOC::DOUBLE: {
                uint64_t b; memcpy(&b, &v, 8);
                put32(p, uint32_t(b >> 32)); put32(p + 4, uint32_t(b));
                break;
            }
            case PPCASM_RELOC::U32: put32(p, (uint32_t)(int64_t)v); break;
            case PPCASM_RELOC::U16: p[0] = uint8_t((uint32_t)(int64_t)v >> 8); p[1] = uint8_t((uint32_t)(int64_t)v); break;
            case PPCASM_RELOC::U8: p[0] = uint8_t((uint32_t)(int64_t)v); break;
            case PPCASM_RELOC::U32_MASKED_IMM: {
                uint32_t op = be32(p), mask = (0xFFFFFFFFu >> (32 - r.m_bitCount)) << r.m_bitOffset;
                op = (op & ~mask) | ((uint32_t((int64_t)v) << r.m_bitOffset) & mask);
                put32(p, op);
                break;
            }
            case PPCASM_RELOC::BRANCH_S26: {
                uint32_t op = be32(p), target = (uint32_t)(int64_t)v, ia = it.address + r.m_byteOffset;
                if (op & 2) op = (op & ~0x3FFFFFCu) | (target & 0x3FFFFFCu);
                else {
                    int64_t d = int64_t(target) - int64_t(ia);
                    if (d < -0x2000000 || d >= 0x2000000) { out.errors.push_back(it.where + ": branch out of range"); break; }
                    op = (op & ~0x3FFFFFCu) | (uint32_t(d) & 0x3FFFFFCu);
                }
                put32(p, op);
                break;
            }
            case PPCASM_RELOC::BRANCH_S16: {
                uint32_t op = be32(p), target = (uint32_t)(int64_t)v, ia = it.address + r.m_byteOffset;
                if (op & 2) op = (op & ~0xFFFCu) | (target & 0xFFFCu);
                else {
                    int64_t d = int64_t(target) - int64_t(ia);
                    if (d < -0x8000 || d >= 0x8000) { out.errors.push_back(it.where + ": conditional branch out of range"); break; }
                    op = (op & ~0xFFFCu) | (uint32_t(d) & 0xFFFCu);
                }
                put32(p, op);
                break;
            }
            }
        }
    }

    // ---- output
    out.cave.assign(caveEnd, 0);
    for (auto& it : items) {
        if (it.inCave) {
            uint32_t off = it.address - kCaveBase;
            if (off + it.bytes.size() <= out.cave.size()) memcpy(out.cave.data() + off, it.bytes.data(), it.bytes.size());
        } else {
            out.writes.push_back({it.address, it.bytes, it.where});
        }
    }
    for (auto& name : branchTargets) {
        auto s = symbols.find(name);
        if (s != symbols.end() && (uint32_t)s->second >= kCaveBase && (uint32_t)s->second < kCaveBase + caveEnd)
            out.caveCodeLabels.push_back((uint32_t)s->second);
    }
    // cave labels that start code (not data) may also be called through pointers: all are entry points
    for (uint32_t a : caveCode) out.caveCodeLabels.push_back(a);
    std::sort(out.caveCodeLabels.begin(), out.caveCodeLabels.end());
    out.caveCodeLabels.erase(std::unique(out.caveCodeLabels.begin(), out.caveCodeLabels.end()), out.caveCodeLabels.end());
    std::sort(out.resumePoints.begin(), out.resumePoints.end());
    out.resumePoints.erase(std::unique(out.resumePoints.begin(), out.resumePoints.end()), out.resumePoints.end());
    out.vars = vars;
    char buf[160];
    snprintf(buf, sizeof buf, "patches: %zu writes into the game, %u bytes of code cave, %zu imports, %zu errors",
             out.writes.size(), caveEnd, out.imports.size(), out.errors.size());
    out.log.push_back(buf);
    return out.errors.empty();
}

} // namespace recomp
