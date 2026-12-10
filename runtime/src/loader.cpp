// Loads an RPX into guest memory: sections at their link addresses, data relocations,
// and the values of data imports.
#include "runtime.h"
#include "rpx/rpx.h"
#include <algorithm>
#include <cstring>

extern const PPCMemoryPatch PPCMemoryPatches[];   // from the recompiler (ppc_patches.cpp; empty without --patch)

namespace cafe {

bool loadExecutable(const std::string& path, LoadedExecutable& out) {
    rpx::Module m;
    try { m = rpx::Module::load(path); }
    catch (const std::exception& e) { log(Log::Error, "cannot load %s: %s", path.c_str(), e.what()); return false; }

    uint32_t loadEnd = 0;
    const rpx::Section* tls = nullptr;
    for (auto& s : m.sections) {
        if (!s.alloc() || s.type == rpx::SHT_RPL_IMPORTS || s.addr >= 0xC0000000u) continue;
        if (s.flags & rpx::SHF_TLS) tls = tls ? tls : &s;
        if (s.type == rpx::SHT_PROGBITS && !s.data.empty()) memcpy(gptr(s.addr), s.data.data(), s.data.size());
        else if (s.type == rpx::SHT_NOBITS) memset(gptr(s.addr), 0, s.size);
        if (s.addr >= MEM2_START) loadEnd = std::max(loadEnd, s.addr + s.size);
        if (s.exec()) { out.textStart = s.addr; out.textEnd = s.addr + s.size; }
    }

    // Relocations inside data sections (code relocations were applied by the recompiler).
    size_t applied = 0, skipped = 0;
    for (auto& r : m.relocations) {
        const rpx::Section* target = r.targetSection < m.sections.size() ? &m.sections[r.targetSection] : nullptr;
        if (!target || target->exec() || !target->alloc() || target->addr >= 0xC0000000u) continue;
        uint32_t v = m.relocTarget(r), at = r.offset;
        switch (r.type) {
        case 1:  wr32(at, v); break;                                   // ADDR32
        case 4:  wr16(at, uint16_t(v)); break;                         // ADDR16_LO
        case 5:  wr16(at, uint16_t(v >> 16)); break;                   // ADDR16_HI
        case 6:  wr16(at, uint16_t((v + 0x8000) >> 16)); break;        // ADDR16_HA
        case 26: wr32(at, v - at); break;                              // REL32
        case 68: wr32(at, 1); break;                                   // DTPMOD32: the executable is TLS module 1
        case 78: wr32(at, (tls && v >= tls->addr) ? v - tls->addr : v); break; // DTPREL32: TLS symbols hold block offsets
        default: skipped++; continue;
        }
        applied++;
    }
    log(Log::Info, "loaded %s: %zu data relocations applied, %zu skipped", path.c_str(), applied, skipped);

    // Data imports: function-pointer variables point at HLE thunks; others get sensible values.
    for (auto& [stub, slot] : m.dataImportSlot) {
        for (auto& imp : m.imports) {
            if (!imp.isData || imp.stubAddr != stub) continue;
            if (HleFunc f = hleFind(imp.library.c_str(), imp.name.c_str())) {
                wr32(slot, hleThunk(f, imp.name.c_str()));
                log(Log::Info, "data import %s.%s -> host function", imp.library.c_str(), imp.name.c_str());
            } else if (imp.name == "__gh_FOPEN_MAX") {
                wr32(slot, 20);
            } else {
                log(Log::Info, "data import %s.%s left zeroed", imp.library.c_str(), imp.name.c_str());
            }
        }
    }

    // Code patches (e.g. FPS++): data edits and the code cave image, written after relocations like Cemu does.
    size_t patches = 0, patchBytes = 0;
    for (auto* p = PPCMemoryPatches; p->bytes; p++) {
        memcpy(gptr(p->address), p->bytes, p->size);
        patches++; patchBytes += p->size;
    }
    if (patches) log(Log::Info, "code patches: %zu memory writes (%zu bytes)", patches, patchBytes);

    out.entry = m.entry;
    out.sdaBase = m.fileInfo.sdaBase;
    out.sda2Base = m.fileInfo.sda2Base;
    out.stackSize = m.fileInfo.stackSize ? m.fileInfo.stackSize : 0x40000;
    out.loadEnd = loadEnd;
    return true;
}

} // namespace cafe
