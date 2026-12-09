// User settings: settings.ini in the folder the game is started from.
//
// The file is created with defaults and comments on first run. Edits are picked up while the game
// is running (the file is re-read when it changes), so settings can be tuned live.
#pragma once

namespace cafe {

struct ColorSettings {
    float brightness = 1.0f;   // multiplies the final image (1.0 = unchanged)
    float contrast   = 1.0f;   // around mid-grey (1.0 = unchanged)
    float saturation = 1.0f;   // 0 = black and white, 1 = unchanged, >1 = more colourful
    float gamma      = 1.0f;   // >1 brightens dark areas, <1 darkens them (1.0 = unchanged)
    float warmth     = 0.0f;   // -1 (cooler, bluer) .. +1 (warmer, more orange); 0 = unchanged
    float red        = 1.0f;   // per-channel multipliers (1.0 = unchanged)
    float green      = 1.0f;
    float blue       = 1.0f;
};

struct UserSettings {
    ColorSettings color;
};

// Returns the current settings, re-reading settings.ini if it changed (checked at most twice a second).
UserSettings settingsGet();

// Loads (or creates) settings.ini. Called once at startup; safe to call again.
void settingsInit();

} // namespace cafe
