// coreinit FS (synchronous API) over host files.
// /vol/content/...  -> update content, then base content (update files override)
// /vol/aoc.../...   -> DLC content
// /vol/save/...     -> ./save/ next to the working directory
#include "runtime.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace cafe {

static std::vector<std::string> g_contentRoots;   // highest priority first
static std::string g_aocRoot;
static std::vector<std::string> g_modAocRoots;     // mods' aoc folders, highest priority first (read-only, over the DLC)
static std::string g_saveRoot = "save";

void fsSetTitleRoots(const std::vector<std::string>& lowToHigh, const std::string& aoc) {
    g_contentRoots.assign(lowToHigh.rbegin(), lowToHigh.rend());
    g_aocRoot = aoc;
    for (auto& r : g_contentRoots) log(Log::Info, "content root: %s", r.c_str());
    if (!aoc.empty()) log(Log::Info, "DLC root: %s", aoc.c_str());
}

static bool resolveIn(const std::string& root, const std::string& rel, std::string& out, bool mustExist) {
    fs::path p = fs::path(root) / fs::path(rel).relative_path();
    if (mustExist && !fs::exists(p)) return false;
    out = p.string();
    return true;
}

// Resolve a guest path. Returns false if it does not exist (for reads).
static bool resolve(std::string path, std::string& host, bool forWrite) {
    if (path.rfind("/vol/content", 0) == 0) {
        std::string rel = path.substr(12);
        for (auto& r : g_contentRoots) if (resolveIn(r, rel, host, true)) return true;
        return false;
    }
    if (path.rfind("/vol/aoc", 0) == 0) {
        // "/vol/aoc<titleid>/..." -> DLC content folder
        if (g_aocRoot.empty()) return false;
        auto slash = path.find('/', 5);
        std::string rel = slash == std::string::npos ? "" : path.substr(slash);
        if (!forWrite)
            for (auto& r : g_modAocRoots) if (resolveIn(r, rel, host, true)) return true;
        return resolveIn(g_aocRoot, rel, host, !forWrite);
    }
    if (path.rfind("/vol/save", 0) == 0) {
        std::string rel = path.substr(9);
        if (forWrite) { fs::create_directories(fs::path(g_saveRoot) / fs::path(rel).relative_path().parent_path()); }
        return resolveIn(g_saveRoot, rel, host, !forWrite);
    }
    return false;
}
bool fsResolve(const std::string& p, std::string& h) { return resolve(p, h, false); }

// The last files the game opened (for crash reports): guest path -> host file it came from.
static std::mutex g_recentMutex;
static std::string g_recent[16];
static unsigned g_recentNext = 0;
static void fsNoteOpen(const std::string& guest, const std::string& host) {
    std::lock_guard lk(g_recentMutex);
    g_recent[g_recentNext++ % 16] = guest + "  <-  " + host;
}
void fsLogRecentOpens() {
    std::lock_guard lk(g_recentMutex);
    const unsigned n = std::min(g_recentNext, 16u);
    log(Log::Error, "last %u files opened (oldest first):", n);
    for (unsigned i = 0; i < n; i++) log(Log::Error, "  %s", g_recent[(g_recentNext - n + i) % 16].c_str());
}
// Mods: each enabled mod's content/ and aoc/ folders are layered over the game files (highest priority first).
void fsAddModRoots(const std::vector<std::string>& contentHighToLow, const std::vector<std::string>& aocHighToLow) {
    g_contentRoots.insert(g_contentRoots.begin(), contentHighToLow.begin(), contentHighToLow.end());
    g_modAocRoots = aocHighToLow;
    for (auto& r : contentHighToLow) log(Log::Info, "mod content: %s", r.c_str());
    for (auto& r : aocHighToLow) log(Log::Info, "mod DLC content: %s", r.c_str());
}

bool fsHasDlc() { return !g_aocRoot.empty() && std::filesystem::exists(g_aocRoot); }

} // namespace cafe

using namespace cafe;

namespace {
constexpr int32_t FS_OK = 0, FS_END = -2, FS_EXISTS = -5, FS_NOT_FOUND = -6, FS_NOT_FILE = -7, FS_NOT_DIR = -8, FS_ACCESS = -9;
struct OpenFile { std::FILE* f = nullptr; std::string path; };
struct OpenDir { std::vector<fs::directory_entry> entries; size_t next = 0; };
std::mutex g_fsMutex;
std::unordered_map<uint32_t, OpenFile> g_files;
std::unordered_map<uint32_t, OpenDir> g_dirs;
uint32_t g_nextHandle = 1;
thread_local int32_t t_lastError = 0;

// path relative to cwd: FS paths without "/vol" are relative to /vol/content (the default cwd)
std::string guestPath(uint32_t a) {
    std::string p = gstr(a);
    if (!p.empty() && p[0] != '/') p = "/vol/content/" + p;
    return p;
}
int32_t fail(int32_t e) { t_lastError = e; return e; }

// FSStat: flags, permission, owner, group, size, allocSize, u64 quota, entryId, u64 ctime, u64 mtime, attributes[48]
void writeStat(uint32_t st, const fs::path& p) {
    memset(gptr(st), 0, 0x64);
    std::error_code ec;
    bool dir = fs::is_directory(p, ec);
    wr32(st + 0x00, dir ? 0x80000000u : 0x01000000u);
    wr32(st + 0x04, 0x660);
    if (!dir) { uint32_t sz = uint32_t(fs::file_size(p, ec)); wr32(st + 0x10, sz); wr32(st + 0x14, sz); }
}
}

HLE_FUNC(coreinit, FSInit) {}
HLE_FUNC(coreinit, FSShutdown) {}
HLE_FUNC(coreinit, FSAddClient) { RET(FS_OK); }
HLE_FUNC(coreinit, FSDelClient) { RET(FS_OK); }
HLE_FUNC(coreinit, FSInitCmdBlock) { memset(gptr(ARG(0)), 0, 0xA80); }
HLE_FUNC(coreinit, FSSetCmdPriority) { RET(FS_OK); }
HLE_FUNC(coreinit, FSSetStateChangeNotification) {}
HLE_FUNC(coreinit, FSGetVolumeState) { RET(1); }        // FS_VOLSTATE_READY
HLE_FUNC(coreinit, FSGetLastError) { RET(t_lastError); }
HLE_FUNC(coreinit, FSGetLastErrorCodeForViewer) { RET(0); }
HLE_FUNC(coreinit, FSGetCwd) { const char* cwd = "/vol/content"; uint32_t n = std::min<uint32_t>(ARG(3), 13); memcpy(gptr(ARG(2)), cwd, n); RET(FS_OK); }

// FSOpenFile(client, block, path, mode, FSFileHandle* out, errMask)
HLE_FUNC(coreinit, FSOpenFile) {
    std::string path = guestPath(ARG(2)), mode = gstr(ARG(3)), host;
    bool write = mode.find_first_of("wa+") != std::string::npos;
    if (!resolve(path, host, write)) { log(Log::Hle, "FSOpenFile %s: not found", path.c_str()); RET(fail(FS_NOT_FOUND)); }
    if (fs::is_directory(host)) RET(fail(FS_NOT_FILE));
    std::string m = mode; if (m.find('b') == std::string::npos) m += 'b';
    std::FILE* f = std::fopen(host.c_str(), m.c_str());
    if (!f) RET(fail(write ? FS_ACCESS : FS_NOT_FOUND));
    fsNoteOpen(path, host);
    std::lock_guard<std::mutex> lk(g_fsMutex);
    uint32_t h = g_nextHandle++;
    g_files[h] = {f, path};
    wr32(ARG(4), h);
    if (g_traceHle) log(Log::Hle, "FSOpenFile %s -> %u", path.c_str(), h);
    RET(FS_OK);
}
HLE_FUNC(coreinit, FSCloseFile) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_files.find(ARG(2));
    if (it == g_files.end()) RET(fail(FS_NOT_FOUND));
    std::fclose(it->second.f); g_files.erase(it);
    RET(FS_OK);
}
// FSReadFile(client, block, dst, size, count, handle, flag, errMask) -> elements read
HLE_FUNC(coreinit, FSReadFile) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_files.find(ARG(5));
    if (it == g_files.end()) RET(fail(FS_NOT_FOUND));
    uint32_t size = ARG(3), count = ARG(4);
    size_t n = std::fread(gptr(ARG(2)), 1, size_t(size) * count, it->second.f);
    RET(size ? uint32_t(n / size) : 0);
}
// FSWriteFile(client, block, src, size, count, handle, flag, errMask)
HLE_FUNC(coreinit, FSWriteFile) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_files.find(ARG(5));
    if (it == g_files.end()) RET(fail(FS_NOT_FOUND));
    uint32_t size = ARG(3), count = ARG(4);
    size_t n = std::fwrite(gptr(ARG(2)), 1, size_t(size) * count, it->second.f);
    RET(size ? uint32_t(n / size) : 0);
}
HLE_FUNC(coreinit, FSFlushFile) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_files.find(ARG(2));
    if (it != g_files.end()) std::fflush(it->second.f);
    RET(FS_OK);
}
HLE_FUNC(coreinit, FSSetPosFile) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_files.find(ARG(2));
    if (it == g_files.end()) RET(fail(FS_NOT_FOUND));
    std::fseek(it->second.f, long(ARG(3)), SEEK_SET);
    RET(FS_OK);
}
// FSGetStatFile(client, block, handle, FSStat* out, errMask)
HLE_FUNC(coreinit, FSGetStatFile) {
    std::string host;
    { std::lock_guard<std::mutex> lk(g_fsMutex);
      auto it = g_files.find(ARG(2));
      if (it == g_files.end()) RET(fail(FS_NOT_FOUND));
      resolve(it->second.path, host, false); }
    writeStat(ARG(3), host);
    RET(FS_OK);
}
// FSGetStat(client, block, path, FSStat* out, errMask)
HLE_FUNC(coreinit, FSGetStat) {
    std::string path = guestPath(ARG(2)), host;
    if (!resolve(path, host, false)) { log(Log::Hle, "FSGetStat %s: not found", path.c_str()); RET(fail(FS_NOT_FOUND)); }
    writeStat(ARG(3), host);
    RET(FS_OK);
}
// FSOpenDir(client, block, path, FSDirHandle* out, errMask)
HLE_FUNC(coreinit, FSOpenDir) {
    std::string path = guestPath(ARG(2));
    OpenDir d;
    std::set<std::string> seen;
    bool any = false;
    // merge directory listings across layers for /vol/content
    std::vector<std::string> hosts;
    if (path.rfind("/vol/content", 0) == 0) {
        for (auto& r : g_contentRoots) { std::string h; if (resolveIn(r, path.substr(12), h, true)) hosts.push_back(h); }
    } else if (path.rfind("/vol/aoc", 0) == 0 && !g_aocRoot.empty()) {
        auto slash = path.find('/', 5);
        std::string rel = slash == std::string::npos ? "" : path.substr(slash);
        for (auto& r : g_modAocRoots) { std::string h; if (resolveIn(r, rel, h, true)) hosts.push_back(h); }
        std::string h; if (resolveIn(g_aocRoot, rel, h, true)) hosts.push_back(h);
    } else { std::string h; if (resolve(path, h, false)) hosts.push_back(h); }
    for (auto& h : hosts) {
        std::error_code ec;
        if (!fs::is_directory(h, ec)) continue;
        any = true;
        for (auto& e : fs::directory_iterator(h, ec))
            if (seen.insert(e.path().filename().string()).second) d.entries.push_back(e);
    }
    if (!any) { log(Log::Hle, "FSOpenDir %s: not found", path.c_str()); RET(fail(FS_NOT_FOUND)); }
    std::lock_guard<std::mutex> lk(g_fsMutex);
    uint32_t h = g_nextHandle++;
    g_dirs[h] = std::move(d);
    wr32(ARG(3), h);
    RET(FS_OK);
}
// FSReadDir(client, block, handle, FSDirEntry* out, errMask): FSStat (0x64) + name[256]
HLE_FUNC(coreinit, FSReadDir) {
    std::lock_guard<std::mutex> lk(g_fsMutex);
    auto it = g_dirs.find(ARG(2));
    if (it == g_dirs.end()) RET(fail(FS_NOT_FOUND));
    auto& d = it->second;
    if (d.next >= d.entries.size()) RET(FS_END);
    auto& e = d.entries[d.next++];
    writeStat(ARG(3), e.path());
    std::string name = e.path().filename().string();
    memset(gptr(ARG(3) + 0x64), 0, 256);
    memcpy(gptr(ARG(3) + 0x64), name.c_str(), std::min<size_t>(name.size(), 255));
    RET(FS_OK);
}
HLE_FUNC(coreinit, FSCloseDir) { std::lock_guard<std::mutex> lk(g_fsMutex); g_dirs.erase(ARG(2)); RET(FS_OK); }
HLE_FUNC(coreinit, FSMakeDir) {
    std::string path = guestPath(ARG(2)), host;
    if (!resolve(path, host, true)) RET(fail(FS_ACCESS));
    std::error_code ec;
    if (fs::exists(host, ec)) RET(fail(FS_EXISTS));
    fs::create_directories(host, ec);
    RET(ec ? fail(FS_ACCESS) : FS_OK);
}
HLE_FUNC(coreinit, FSRemove) {
    std::string path = guestPath(ARG(2)), host;
    if (!resolve(path, host, false)) RET(fail(FS_NOT_FOUND));
    std::error_code ec;
    fs::remove_all(host, ec);
    RET(FS_OK);
}
