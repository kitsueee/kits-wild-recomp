// Link check: the runtime with empty game tables, to find unresolved symbols without the game code.
#include "ppc_context.h"
struct PPCFuncMapping { uint32_t guest; PPCFunc* host; };
extern const PPCFuncMapping PPCFuncMappings[] = {{0, nullptr}};
extern const PPCFuncMapping PPCImportMappings[] = {{0, nullptr}};
extern const PPCImportInfo PPCFuncImports[] = {{nullptr, nullptr, 0}};
extern const PPCMemoryPatch PPCMemoryPatches[] = {{0, 0, nullptr}};
extern const char* const PPCPatchPacks[] = {nullptr};
