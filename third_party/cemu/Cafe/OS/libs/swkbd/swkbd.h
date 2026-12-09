// Stand-in (botw-recomp, MIT): no software keyboard overlay
#pragma once
namespace swkbd { inline void render(bool) {} }
inline void swkbd_render(bool) {}
inline bool swkbd_hasKeyboardInputHook() { return false; }
inline void swkbd_keyInput(uint32) {}
