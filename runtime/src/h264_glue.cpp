// Glue between the runtime and Cemu's h264 library (movie playback): module registration and the host events
// the library uses between the game's thread and its decoder thread.
#include "Common/precompiled.h"
#include "runtime.h"
#include "Cafe/OS/RPL/COSModule.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace H264 { COSModule* GetModule(); }

namespace coreinit {
namespace {
struct HostEvent {
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false;
    bool autoReset = true;
};
HostEvent& eventFor(const OSEvent* ev) {
    static std::mutex s_lock;
    static std::unordered_map<const OSEvent*, std::unique_ptr<HostEvent>> s_events;
    std::lock_guard lk(s_lock);
    auto& e = s_events[ev];
    if (!e) e = std::make_unique<HostEvent>();
    return *e;
}
}

void OSInitEvent(OSEvent* ev, OSEvent::EVENT_STATE initialState, OSEvent::EVENT_MODE mode) {
    auto& e = eventFor(ev);
    std::lock_guard lk(e.m);
    e.signaled = initialState == OSEvent::EVENT_STATE::STATE_SIGNALED;
    e.autoReset = mode == OSEvent::EVENT_MODE::MODE_AUTO;
}
void OSSignalEvent(OSEvent* ev) {
    auto& e = eventFor(ev);
    { std::lock_guard lk(e.m); e.signaled = true; }
    if (e.autoReset) e.cv.notify_one(); else e.cv.notify_all();
}
void OSResetEvent(OSEvent* ev) {
    auto& e = eventFor(ev);
    std::lock_guard lk(e.m);
    e.signaled = false;
}
void OSWaitEvent(OSEvent* ev) {
    auto& e = eventFor(ev);
    std::unique_lock lk(e.m);
    e.cv.wait(lk, [&] { return e.signaled; });
    if (e.autoReset) e.signaled = false;
}
} // namespace coreinit

namespace cafe {
void h264Register() {
    COSModule* m = H264::GetModule();
    m->RPLMapped();
    m->rpl_entry(0, coreinit::RplEntryReason::Loaded);
}
} // namespace cafe

// Guest stack allocations for host code (Cemu's StackAllocator): move the current guest thread's r1.
uint8* PPCInterpreter_PushAndReturnStackPointer(sint32 offset) {
    PPCContext* ctx = cafe::currentGuestContext();
    ctx->r[1] -= offset;
    return memory_getPointerFromVirtualOffset(ctx->r[1]);
}
void PPCInterpreterModifyStackPointer(sint32 offset) {
    cafe::currentGuestContext()->r[1] -= offset;
}
