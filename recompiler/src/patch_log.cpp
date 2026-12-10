// Logging for Cemu code used by the recompiler tools (the assembler logs a few internal messages).
#include "Common/precompiled.h"
#include "Cemu/Logging/CemuLogging.h"
#include <cstdio>

uint64 s_loggingFlagMask = cemuLog_getFlag(LogType::Force);
bool cemuLog_log(LogType, std::string_view text) {
    fprintf(stderr, "%.*s\n", (int)text.size(), text.data());
    return true;
}
