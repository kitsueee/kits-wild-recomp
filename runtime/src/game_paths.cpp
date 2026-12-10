// Finding the user's own dump of the game: command-line folders, else settings.ini [game], else (Windows) ask
// with a folder picker and remember the answer. No emulator install is needed: any folders with the right layout work.
#include "runtime.h"
#include "settings.h"
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#include <shobjidl.h>
#endif

namespace fs = std::filesystem;

namespace cafe {
namespace {

bool isBase(const std::string& d)   { return !d.empty() && fs::is_directory(fs::path(d) / "content") && fs::is_directory(fs::path(d) / "code"); }
bool isUpdate(const std::string& d) { return !d.empty() && fs::exists(fs::path(d) / "code" / "U-King.rpx"); }
bool isDlc(const std::string& d)    { return !d.empty() && fs::is_directory(fs::path(d) / "content"); }

#if defined(_WIN32)
std::string pickFolder(const wchar_t* title) {
    std::string result;
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title);
        if (SUCCEEDED(dlg->Show(nullptr))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    result = fs::path(path).string();
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return result;
}

void message(const char* text) { MessageBoxA(nullptr, text, "Breath of the Wild", MB_OK | MB_ICONINFORMATION); }

// keep asking until the folder looks right or the user cancels
std::string askFor(const wchar_t* title, bool (*valid)(const std::string&), const char* wrong) {
    for (;;) {
        std::string d = pickFolder(title);
        if (d.empty()) return {};
        if (valid(d)) return d;
        message(wrong);
    }
}
#endif

// The project's own game/ folder (game/base, game/update, game/dlc), found next to the working directory or above
// the executable (build-game/botw.exe -> <project>/game). Ignored by git: the user's dump never leaves their PC.
std::string findProjectGameFolder() {
    std::vector<fs::path> starts{fs::current_path()};
#if defined(_WIN32)
    char exe[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH)) starts.push_back(fs::path(exe).parent_path());
#else
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) starts.push_back(exe.parent_path());
#endif
    for (fs::path p : starts) {
        for (int up = 0; up < 4 && !p.empty(); up++, p = p.parent_path()) {
            if (isUpdate((p / "game" / "update").string())) return (p / "game").string();
            if (p == p.parent_path()) break;
        }
    }
    return {};
}

} // namespace

bool resolveGameFolders(std::vector<std::string>& dirs) {
    UserSettings s = settingsGet();
    bool changed = false;
    if (dirs.size() < 2) {
        // 1. the project's game/ folder, 2. folders saved in settings.ini [game]
        std::string g = findProjectGameFolder();
        if (!g.empty()) {
            dirs = {(fs::path(g) / "base").string(), (fs::path(g) / "update").string()};
            if (isDlc((fs::path(g) / "dlc").string())) dirs.push_back((fs::path(g) / "dlc").string());
            log(Log::Info, "game files: %s", g.c_str());
            return isBase(dirs[0]) || (log(Log::Error, "game/base has no code and content folders"), false);
        }
        dirs = {s.game.base, s.game.update};
        if (!s.game.dlc.empty()) dirs.push_back(s.game.dlc);
    }
#if defined(_WIN32)
    if (!isBase(dirs[0]) || !isUpdate(dirs[1])) {
        message("Game files not found. The easiest way: copy your own dump into the project's game folder:\n"
                "  game\\base    (base game: code, content, meta)\n"
                "  game\\update  (update v208: code\\U-King.rpx ...)\n"
                "  game\\dlc     (optional: content)\n\n"
                "Or choose the folders now; they are remembered in settings.ini.\n\n"
                "1. Base game: the folder that contains code, content and meta.\n"
                "2. Update (v1.5.0 / v208): the folder whose code folder contains U-King.rpx.\n"
                "3. DLC (optional): the folder that contains content. Cancel to skip.");
        if (!isBase(dirs[0])) {
            dirs[0] = askFor(L"Base game folder (contains code, content, meta)", isBase,
                             "That folder has no code and content folders. Pick the base game's title folder.");
            if (dirs[0].empty()) return false;
        }
        if (!isUpdate(dirs[1])) {
            dirs[1] = askFor(L"Update folder (its code folder contains U-King.rpx)", isUpdate,
                             "No code\\U-King.rpx in that folder. Pick the update's title folder (v208).");
            if (dirs[1].empty()) return false;
        }
        std::string dlc = askFor(L"DLC folder (optional, Cancel to skip)", isDlc, "That folder has no content folder.");
        if (dirs.size() > 2) dirs[2] = dlc; else if (!dlc.empty()) dirs.push_back(dlc);
        changed = true;
    }
#endif
    if (!isBase(dirs[0]) || !isUpdate(dirs[1])) {
        log(Log::Error, "game folders not set or wrong. Pass <base> <update> [dlc] on the command line or set them in "
                        "settings.ini [game] (base: has code/ and content/, update: has code/U-King.rpx)");
        return false;
    }
    if (changed || s.game.base != dirs[0] || s.game.update != dirs[1] || s.game.dlc != (dirs.size() > 2 ? dirs[2] : "")) {
        s.game.base = dirs[0];
        s.game.update = dirs[1];
        s.game.dlc = dirs.size() > 2 ? dirs[2] : "";
        settingsSet(s);   // remembered for next time
    }
    return true;
}

// Copies an existing save (for example Cemu's mlc01/usr/save/00050000/101c9400) into ./save/user. The current
// saves are moved to save_backup_<date>_<time>/ first, so nothing is lost. Returns false if nothing was copied.
bool importSave(const std::string& from) {
    std::error_code ec;
    fs::path src = from;
    if (fs::is_directory(src / "user")) src /= "user";
    else if (!(fs::is_directory(src / "80000001") || fs::is_directory(src / "common"))) {
        log(Log::Error, "save import: %s has no user, 80000001 or common folder", from.c_str());
        return false;
    }
    fs::path dst = fs::path("save") / "user";
    if (fs::exists(dst) && !fs::is_empty(dst, ec)) {
        char name[64];
        time_t t = time(nullptr);
        strftime(name, sizeof name, "save_backup_%Y%m%d_%H%M%S", localtime(&t));
        fs::rename("save", name, ec);
        if (ec) { log(Log::Error, "save import: could not back up the current saves (%s)", ec.message().c_str()); return false; }
        log(Log::Info, "save import: current saves moved to %s", name);
    }
    fs::create_directories(dst, ec);
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) { log(Log::Error, "save import: copy failed (%s)", ec.message().c_str()); return false; }
    log(Log::Info, "save import: copied %s into save/user", src.string().c_str());
    return true;
}

#if defined(_WIN32)
std::string pickSaveFolder() {
    return pickFolder(L"Save folder to import (for Cemu: mlc01\\usr\\save\\00050000\\101c9400)");
}
#else
std::string pickSaveFolder() { return {}; }
#endif

} // namespace cafe
