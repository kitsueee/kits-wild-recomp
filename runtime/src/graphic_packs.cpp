// Cemu graphic packs in mods/: rules.txt presets, [TextureRedefine] rules and replacement shaders
// (<base hash>_<aux hash>_ps.txt / _vs.txt / _gs.txt), read the way Cemu reads them so packs can be copied in as
// they are. Code patches (patch_*.asm) are applied when the game code is generated (cafe-recomp --mods).
// Output/upscaling/downscaling shaders (output.glsl etc.) aren't used yet.
#include "graphic_packs.h"
#include "settings.h"
#include "runtime.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace cafe {

// ------------------------------------------------------------------ expressions
// Numbers (decimal, hex, float), $variables, + - * / %, unary - and !, comparisons, && ||, parentheses.
namespace {
struct Var { double value = 0; bool isInt = false; };
using VarMap = std::map<std::string, Var>;

class Expr {
public:
    Expr(std::string_view s, const VarMap& vars) : m_s(s), m_vars(vars) {}
    double run() { double v = orExpr(); skip(); if (m_p != m_s.size()) throw std::runtime_error("unexpected text"); return v; }
private:
    std::string_view m_s; size_t m_p = 0; const VarMap& m_vars;
    void skip() { while (m_p < m_s.size() && std::isspace((unsigned char)m_s[m_p])) m_p++; }
    bool eat(std::string_view t) { skip(); if (m_s.substr(m_p, t.size()) == t) { m_p += t.size(); return true; } return false; }
    double orExpr() { double v = andExpr(); while (eat("||")) { double r = andExpr(); v = (v != 0 || r != 0) ? 1 : 0; } return v; }
    double andExpr() { double v = cmpExpr(); while (eat("&&")) { double r = cmpExpr(); v = (v != 0 && r != 0) ? 1 : 0; } return v; }
    double cmpExpr() {
        double v = addExpr();
        for (;;) {
            if (eat("==")) v = v == addExpr(); else if (eat("!=")) v = v != addExpr();
            else if (eat("<=")) v = v <= addExpr(); else if (eat(">=")) v = v >= addExpr();
            else if (eat("<")) v = v < addExpr(); else if (eat(">")) v = v > addExpr();
            else return v;
        }
    }
    double addExpr() { double v = mulExpr(); for (;;) { if (eat("+")) v += mulExpr(); else if (eat("-")) v -= mulExpr(); else return v; } }
    double mulExpr() {
        double v = unary();
        for (;;) {
            if (eat("*")) v *= unary(); else if (eat("/")) v /= unary(); else if (eat("%")) v = std::fmod(v, unary());
            else return v;
        }
    }
    double unary() { if (eat("-")) return -unary(); if (eat("+")) return unary(); if (eat("!")) return unary() == 0 ? 1 : 0; return atom(); }
    double atom() {
        skip();
        if (eat("(")) { double v = orExpr(); if (!eat(")")) throw std::runtime_error("missing )"); return v; }
        if (m_p < m_s.size() && m_s[m_p] == '$') {
            size_t b = m_p++;
            while (m_p < m_s.size() && (std::isalnum((unsigned char)m_s[m_p]) || m_s[m_p] == '_')) m_p++;
            auto it = m_vars.find(std::string(m_s.substr(b, m_p - b)));
            if (it == m_vars.end()) throw std::runtime_error("unknown variable " + std::string(m_s.substr(b, m_p - b)));
            return it->second.value;
        }
        std::string num(m_s.substr(m_p));
        char* end = nullptr;
        double v = (num.size() > 2 && num[0] == '0' && (num[1] == 'x' || num[1] == 'X')) ? double(strtoull(num.c_str(), &end, 16)) : strtod(num.c_str(), &end);
        if (end == num.c_str()) throw std::runtime_error("expected a number");
        m_p += size_t(end - num.c_str());
        return v;
    }
};
double evalExpr(std::string_view s, const VarMap& vars) { return Expr(s, vars).run(); }

std::string trim(std::string s) {
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}
std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string unquote(std::string v) { v = trim(v); if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2); return v; }
std::string stripComment(const std::string& l) {
    bool q = false;
    for (size_t i = 0; i < l.size(); i++) {
        if (l[i] == '"') q = !q;
        else if (!q && (l[i] == '#' || (l[i] == ';'))) return l.substr(0, i);
    }
    return l;
}

struct Section { std::string name; std::vector<std::pair<std::string, std::string>> kv; };
std::vector<Section> readIni(const fs::path& p) {
    std::vector<Section> out;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        line = trim(stripComment(line));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') { out.push_back({trim(line.substr(1, line.size() - 2)), {}}); continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos || out.empty()) continue;
        out.back().kv.push_back({trim(line.substr(0, eq)), trim(line.substr(eq + 1))});
    }
    return out;
}

struct Preset { std::string name, category, condition; bool isDefault = false; std::vector<std::pair<std::string, std::string>> vars; };

// splits "$name:int" into name and int flag
void varKey(const std::string& key, std::string& name, bool& isInt) {
    size_t c = key.find(':');
    name = trim(key.substr(0, c));
    isInt = c != std::string::npos && lower(trim(key.substr(c + 1))) == "int";
}

struct Pack {
    std::string folder, name;
    int version = 0;
    std::vector<GpTextureRule> rules;
    std::vector<GpShader> shaders;
    std::vector<GpPresetCategory> categories;
};

std::mutex s_mtx;
bool s_loaded = false;
std::vector<Pack> s_packs;

std::vector<int> parseList(const std::string& v, const VarMap& vars) {
    std::vector<int> out;
    std::stringstream ss(v);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok = trim(tok);
        if (!tok.empty()) out.push_back((int)evalExpr(tok, vars));
    }
    return out;
}

// Reads presets and picks one per category (the saved choice, else the default, else the first that applies).
VarMap resolvePresets(const std::vector<Section>& ini, const std::map<std::string, std::string>& choices,
                      std::vector<GpPresetCategory>* categoriesOut, std::vector<std::string>& log) {
    VarMap vars;
    std::vector<Preset> presets;
    for (auto& s : ini) {
        const std::string sn = lower(s.name);
        if (sn == "default") {
            for (auto& [k, v] : s.kv) {
                if (k.empty() || k[0] != '$') continue;
                std::string n; bool isInt; varKey(k, n, isInt);
                try { vars[n] = {evalExpr(unquote(v), vars), isInt}; } catch (const std::exception& e) { log.push_back("[Default] " + n + ": " + e.what()); }
            }
        } else if (sn == "preset") {
            Preset p;
            for (auto& [k, v] : s.kv) {
                const std::string lk = lower(k);
                if (lk == "name") p.name = unquote(v);
                else if (lk == "category") p.category = unquote(v);
                else if (lk == "default") p.isDefault = unquote(v) == "1" || lower(unquote(v)) == "true";
                else if (lk == "condition") p.condition = unquote(v);
                else if (!k.empty() && k[0] == '$') p.vars.push_back({k, unquote(v)});
            }
            presets.push_back(std::move(p));
        }
    }
    std::vector<std::string> cats;
    for (auto& p : presets) if (std::find(cats.begin(), cats.end(), p.category) == cats.end()) cats.push_back(p.category);
    auto apply = [&](const Preset& p) {
        for (auto& [k, v] : p.vars) {
            std::string n; bool isInt; varKey(k, n, isInt);
            try { vars[n] = {evalExpr(v, vars), isInt || (vars.count(n) && vars[n].isInt)}; } catch (...) {}
        }
    };
    std::map<std::string, const Preset*> picked;
    for (int pass = 0; pass < 3; pass++) {   // conditions can depend on presets of other categories
        for (auto& cat : cats) {
            auto visible = [&](const Preset& p) {
                if (p.category != cat) return false;
                if (p.condition.empty()) return true;
                try { return evalExpr(p.condition, vars) != 0; } catch (...) { return pass == 0; }
            };
            const Preset* pick = nullptr;
            auto ch = choices.find(cat);
            if (ch != choices.end()) for (auto& p : presets) if (visible(p) && p.name == ch->second) { pick = &p; break; }
            if (!pick) for (auto& p : presets) if (visible(p) && p.isDefault) { pick = &p; break; }
            if (!pick) for (auto& p : presets) if (visible(p)) { pick = &p; break; }
            if (!pick) continue;
            picked[cat] = pick;
            apply(*pick);
        }
    }
    if (categoriesOut) {
        for (auto& cat : cats) {
            GpPresetCategory c;
            c.category = cat;
            for (auto& p : presets) {
                if (p.category != cat) continue;
                bool vis = true;
                if (!p.condition.empty()) { try { vis = evalExpr(p.condition, vars) != 0; } catch (...) {} }
                if (vis && std::find(c.presets.begin(), c.presets.end(), p.name) == c.presets.end()) c.presets.push_back(p.name);
            }
            if (picked.count(cat)) c.active = picked[cat]->name;
            if (!c.presets.empty()) categoriesOut->push_back(std::move(c));
        }
    }
    return vars;
}

std::string applyShaderVars(std::string src, const VarMap& vars, bool& ok) {
    ok = true;
    for (size_t p = src.find('$'); p != std::string::npos; p = src.find('$', p)) {
        size_t e = p + 1;
        while (e < src.size() && (std::isalnum((unsigned char)src[e]) || src[e] == '_')) e++;
        auto it = vars.find(src.substr(p, e - p));
        if (it == vars.end()) { ok = false; p = e; continue; }
        char buf[64];
        if (it->second.isInt) snprintf(buf, sizeof buf, "%d", (int)it->second.value);
        else snprintf(buf, sizeof buf, "%f", it->second.value);
        src.replace(p, e - p, buf);
        p += strlen(buf);
    }
    return src;
}

bool loadPack(const fs::path& dir, const std::map<std::string, std::string>& choices, Pack& pack, std::vector<std::string>& log, bool wantContent) {
    std::error_code ec;
    if (!fs::exists(dir / "rules.txt", ec)) return false;
    auto ini = readIni(dir / "rules.txt");
    pack.folder = dir.filename().string();
    pack.name = pack.folder;
    for (auto& s : ini) {
        if (lower(s.name) != "definition") continue;
        for (auto& [k, v] : s.kv) {
            const std::string lk = lower(k);
            if (lk == "name") pack.name = unquote(v);
            else if (lk == "version") pack.version = atoi(unquote(v).c_str());
        }
    }
    VarMap vars = resolvePresets(ini, choices, &pack.categories, log);
    if (!wantContent) return true;
    for (auto& s : ini) {
        if (lower(s.name) != "textureredefine") continue;
        GpTextureRule r;
        try {
            for (auto& [k, vRaw] : s.kv) {
                const std::string lk = lower(k), v = unquote(vRaw);
                auto num = [&] { return evalExpr(v, vars); };
                if (lk == "width") r.width = (int)num();
                else if (lk == "height") r.height = (int)num();
                else if (lk == "depth") r.depth = (int)num();
                else if (lk == "inmem1") r.inMem1 = num() != 0 ? 1 : 0;
                else if (lk == "formats") r.formats = parseList(v, vars);
                else if (lk == "formatsexcluded") r.formatsExcluded = parseList(v, vars);
                else if (lk == "tilemodes") r.tileModes = parseList(v, vars);
                else if (lk == "tilemodesexcluded") r.tileModesExcluded = parseList(v, vars);
                else if (lk == "overwritewidth") r.overwriteWidth = (int)num();
                else if (lk == "overwriteheight") r.overwriteHeight = (int)num();
                else if (lk == "overwritedepth") r.overwriteDepth = (int)num();
                else if (lk == "overwriteformat") r.overwriteFormat = (int)num();
                else if (lk == "overwritelodbias") r.overwriteLodBias = (int)(num() * 64.0);
                else if (lk == "overwriterelativelodbias") r.overwriteRelativeLodBias = (int)(num() * 64.0);
                else if (lk == "overwriteanisotropy") {
                    const int a = (int)num();
                    r.overwriteAnisotropy = a == 1 ? 0 : a == 2 ? 1 : a == 4 ? 2 : a == 8 ? 3 : a == 16 ? 4 : -1;
                }
            }
            pack.rules.push_back(r);
        } catch (const std::exception& e) {
            log.push_back(pack.name + ": [TextureRedefine] skipped: " + e.what());
        }
    }
    // replacement shaders; packs older than version 4 were written for OpenGL and are skipped (as in Cemu)
    int unsupportedVars = 0;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string fn = e.path().filename().string();
        unsigned long long base = 0, aux = 0;
        char kind[64] = {};
        if (fn.size() > 60 || sscanf(fn.c_str(), "%llx_%llx_%63s", &base, &aux, kind) != 3) continue;
        std::string k = lower(kind);
        if (k.find("msl") != std::string::npos) continue;   // Metal versions
        int type = k.rfind("ps", 0) == 0 ? 1 : k.rfind("vs", 0) == 0 ? 0 : k.rfind("gs", 0) == 0 ? 2 : -1;
        if (type < 0 || pack.version <= 3) continue;
        std::ifstream f(e.path(), std::ios::binary);
        std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        bool ok;
        src = applyShaderVars(std::move(src), vars, ok);
        if (!ok) unsupportedVars++;
        pack.shaders.push_back({base, aux, type, std::move(src)});
    }
    if (unsupportedVars) log.push_back(pack.name + ": " + std::to_string(unsupportedVars) + " shaders use unknown preset variables");
    for (const char* f : {"output.glsl", "upscaling.glsl", "downscaling.glsl"})
        if (fs::exists(dir / f, ec)) log.push_back(pack.name + ": " + f + " (screen output shader) isn't supported yet and is skipped");
    return true;
}

void loadLocked() {
    if (s_loaded) return;
    s_loaded = true;
    const fs::path root = modsFolder();
    const UserSettings st = settingsGet();
    for (const auto& folder : modsStartupFolders()) {
        std::map<std::string, std::string> choices;
        for (auto& m : st.mods) if (m.folder == folder) choices = m.presets;
        Pack pack;
        std::vector<std::string> log;
        if (!loadPack(root / folder, choices, pack, log, true)) continue;
        for (auto& l : log) cafe::log(Log::Warn, "graphic pack %s", l.c_str());
        if (!pack.rules.empty() || !pack.shaders.empty())
            cafe::log(Log::Info, "graphic pack \"%s\": %zu texture rules, %zu replacement shaders", pack.name.c_str(), pack.rules.size(), pack.shaders.size());
        for (auto& c : pack.categories)
            cafe::log(Log::Info, "graphic pack \"%s\": %s = %s", pack.name.c_str(), c.category.empty() ? "preset" : c.category.c_str(), c.active.c_str());
        s_packs.push_back(std::move(pack));
    }
}
} // namespace

std::vector<GpPackView> graphicPacksActive() {
    std::lock_guard lk(s_mtx);
    loadLocked();
    std::vector<GpPackView> out;
    for (auto& p : s_packs) if (!p.rules.empty()) out.push_back({p.name, &p.rules});
    return out;
}

const std::string* graphicPacksFindShader(uint64_t base, uint64_t aux, int type) {
    std::lock_guard lk(s_mtx);
    loadLocked();
    for (auto& p : s_packs)
        for (auto& s : p.shaders)
            if (s.base == base && s.aux == aux && s.type == type) return &s.source;
    return nullptr;
}

std::vector<GpPresetCategory> graphicPackPresets(const std::string& folder, const std::map<std::string, std::string>& choices) {
    Pack pack;
    std::vector<std::string> log;
    if (!loadPack(fs::path(modsFolder()) / folder, choices, pack, log, false)) return {};
    return pack.categories;
}

} // namespace cafe
