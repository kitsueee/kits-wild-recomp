// Stand-in for Cemu's fsc.h (botw-recomp, MIT): the renderer only uses it for the optional boot
// sound and boot image, which are skipped (files are reported as missing).
#pragma once
#include "Common/precompiled.h"
class FSCVirtualFile {};
enum class FSC_ACCESS_FLAG : uint32 { NONE = 0, READ_PERMISSION = 1, WRITE_PERMISSION = 2, OPEN_FILE = 4, OPEN_DIR = 8 };
inline FSC_ACCESS_FLAG operator|(FSC_ACCESS_FLAG a, FSC_ACCESS_FLAG b) { return FSC_ACCESS_FLAG(uint32(a) | uint32(b)); }
constexpr sint32 FSC_STATUS_UNDEFINED = -1, FSC_STATUS_OK = 0, FSC_STATUS_FILE_NOT_FOUND = 1;
inline bool fsc_doesFileExist(const char*) { return false; }
inline FSCVirtualFile* fsc_open(const char*, FSC_ACCESS_FLAG, sint32* status) { if (status) *status = FSC_STATUS_FILE_NOT_FOUND; return nullptr; }
inline uint32 fsc_getFileSize(FSCVirtualFile*) { return 0; }
inline uint32 fsc_readFile(FSCVirtualFile*, void*, uint32) { return 0; }
inline void fsc_close(FSCVirtualFile*) {}
