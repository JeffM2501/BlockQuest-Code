#pragma once
// Platform & input shim for the raylib test branch.
// Converts raylib's polling input API into per-frame InputEvents and provides Win32 fallbacks for
// OS features raylib does not wrap (process spawning, native file dialogs).

#include <glm/vec2.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bq::client
{

enum KeyMod : uint32_t
{
    ModNone = 0,
    ModShift = 1 << 0,
    ModCtrl = 1 << 1,
    ModAlt = 1 << 2,
};

struct InputEvent
{
    enum class Type
    {
        KeyDown,
        KeyUp,
        TextInput,
        MouseMove,
        MouseDown,
        MouseUp,
        MouseWheel,
    };

    Type type = Type::KeyDown;
    int key = 0;        // raylib KeyboardKey (KEY_*)
    uint32_t mods = 0;  // KeyMod bitmask
    bool repeat = false;
    std::string text;   // UTF-8 for TextInput
    glm::vec2 pos{0.0f};
    glm::vec2 delta{0.0f};
    int button = 0;     // 1=left, 2=middle, 3=right
    glm::vec2 wheel{0.0f};
};

// RAYLIB-GAP 3.10: raylib has no event queue or callbacks exposed, so we reconstruct an
// approximate per-frame event list from GetKeyPressed(), GetCharPressed(), and state diffs.
// Intra-frame ordering between different event types is lost.
std::vector<InputEvent> pollInputEvents();
void resetInputState();
uint32_t currentKeyMods();

// RAYLIB-GAP 3.10: raylib has no SDL_StartTextInput / SDL_StopTextInput or IME control.
inline void setTextInputActive(bool /*active*/) {}

// RAYLIB-GAP: raylib has no process-spawning API (replaces SDL_CreateProcess).
// If `outHandle` is non-null, stores a process handle for pollProcess(); otherwise detaches.
bool launchProcess(const std::vector<std::string>& args, void** outHandle = nullptr);
// Non-blocking poll; returns true when exited (sets exitCode and closes handle).
bool pollProcess(void*& handle, int& exitCode);

// RAYLIB-GAP: raylib has no native open-file dialog (replaces SDL_ShowOpenFileDialog).
// `filterExts` is semicolon-separated wildcards like "*.glb;*.gltf" or "*.json".
std::optional<std::string> openFileDialog(const char* title, const char* filterDesc, const char* filterExts);

} // namespace bq::client
