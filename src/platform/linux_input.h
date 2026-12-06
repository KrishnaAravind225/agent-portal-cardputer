#pragma once

#include "lvgl.h"

#include <cstddef>
#include <cstdint>

namespace platform {

constexpr size_t kNavKeyCount = 5;
constexpr uint32_t kSpecialKeyBase = 0x200000U;
constexpr uint32_t kKeyPrintScreen = kSpecialKeyBase | 18U;
constexpr uint32_t kKeyHelp = kSpecialKeyBase | 19U;

using KeyReleaseListener = void (*)(uint32_t key, const char* key_name, void* user_data);
using GlobalKeyListener = bool (*)(uint32_t key,
                                   const char* key_name,
                                   bool long_pressed,
                                   void* user_data);

void init_key_input(lv_display_t* display);
void attach_key_router(lv_indev_t* indev);
void set_nav_shortcut_mode(bool enabled);
void register_nav_button(size_t index, lv_obj_t* button);
void unregister_nav_button(size_t index, lv_obj_t* button);
void set_key_release_listener(KeyReleaseListener listener, void* user_data);
void clear_key_release_listener(KeyReleaseListener listener, void* user_data);
void set_global_key_listener(GlobalKeyListener listener, void* user_data);
void clear_global_key_listener(GlobalKeyListener listener, void* user_data);
const char* describe_key(uint32_t key);

// --- Agent screen helpers ---------------------------------------------------

// When false, the application-level ESC/exit shortcuts step aside so focused
// widgets (text areas, lists) receive key events. Help and screenshot still work.
void set_app_shortcuts_enabled(bool enabled);
bool app_shortcuts_enabled();

// Returns the focus group used by text input widgets on the agent screens.
// Reuses the simulator's default keypad group when present and attaches it to
// any keypad input device that does not already have one.
lv_group_t* ensure_key_group();

// Clears stale widgets from the focus group when a new screen is built.
void reset_key_group();

} // namespace platform
