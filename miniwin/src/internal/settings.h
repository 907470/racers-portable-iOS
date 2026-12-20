#pragma once

// [library:input] In-app settings panel for touch devices: a gear button in the menus opens a translucent panel
// of options (anti-aliasing, texture filtering, menu font, touch controls). Values are applied live where
// possible, exported to the RACERS_* environment and written back to env.txt in the working directory.

class MiniwinRenderBackend;

// Draws the gear (menus, after the first touch) and the open panel. Needs a backend with overlay text support
// and a loaded font; otherwise it draws nothing.
void MiniwinSettings_Emit(MiniwinRenderBackend* p_backend);

// A finger went down at drawable pixel (p_x, p_y). p_menuMode is true while the menus are showing. Returns true
// when the panel consumed it (the touch layer must then ignore the finger).
bool MiniwinSettings_HandleDown(float p_x, float p_y, bool p_menuMode);

// Touch-layer hooks used by the panel (dinput/touch.cpp): re-read the touch RACERS_* variables, and whether the
// menus are showing with the touchscreen in use (so the gear may be drawn).
void MiniwinTouch_ReloadSettings();
bool MiniwinTouch_MenuActive();
