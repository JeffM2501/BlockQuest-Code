#include "Platform.h"

#include <raylib.h>

#include <array>

namespace bq::client
{

namespace
{

constexpr int kMaxTrackedKey = 350;
std::array<bool, kMaxTrackedKey> g_prevKeys{};
std::array<bool, 3> g_prevMouse{};
glm::vec2 g_prevMousePos{0.0f};
bool g_hasPrevMousePos = false;

std::string encodeUtf8(int cp)
{
    std::string out;
    if (cp <= 0) return out;
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    return out;
}

} // namespace

uint32_t currentKeyMods()
{
    uint32_t m = ModNone;
    if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) m |= ModShift;
    if (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)) m |= ModCtrl;
    if (IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT)) m |= ModAlt;
    return m;
}

void resetInputState()
{
    g_prevKeys.fill(false);
    g_prevMouse.fill(false);
    g_hasPrevMousePos = false;
    while (GetKeyPressed() != 0) {}
    while (GetCharPressed() != 0) {}
}

std::vector<InputEvent> pollInputEvents()
{
    std::vector<InputEvent> out;
    const uint32_t mods = currentKeyMods();

    // 1. Key-down / repeat / key-up via state diff + IsKeyPressedRepeat.
    for (int k = 1; k < kMaxTrackedKey; ++k)
    {
        const bool down = IsKeyDown(k);
        if (down && !g_prevKeys[k])
        {
            InputEvent ev;
            ev.type = InputEvent::Type::KeyDown;
            ev.key = k;
            ev.mods = mods;
            ev.repeat = false;
            out.push_back(std::move(ev));
        }
        else if (down && IsKeyPressedRepeat(k))
        {
            InputEvent ev;
            ev.type = InputEvent::Type::KeyDown;
            ev.key = k;
            ev.mods = mods;
            ev.repeat = true;
            out.push_back(std::move(ev));
        }
        else if (!down && g_prevKeys[k])
        {
            InputEvent ev;
            ev.type = InputEvent::Type::KeyUp;
            ev.key = k;
            ev.mods = mods;
            out.push_back(std::move(ev));
        }
        g_prevKeys[k] = down;
    }
    // Drain GetKeyPressed() queue so it doesn't accumulate.
    while (GetKeyPressed() != 0) {}

    // 2. Text input from GetCharPressed().
    for (int cp = GetCharPressed(); cp != 0; cp = GetCharPressed())
    {
        InputEvent ev;
        ev.type = InputEvent::Type::TextInput;
        ev.mods = mods;
        ev.text = encodeUtf8(cp);
        if (!ev.text.empty()) out.push_back(std::move(ev));
    }

    // 3. Mouse motion.
    const Vector2 mp = GetMousePosition();
    const Vector2 md = GetMouseDelta();
    const glm::vec2 pos{mp.x, mp.y};
    if (!g_hasPrevMousePos)
    {
        g_prevMousePos = pos;
        g_hasPrevMousePos = true;
    }
    if (md.x != 0.0f || md.y != 0.0f || pos != g_prevMousePos)
    {
        InputEvent ev;
        ev.type = InputEvent::Type::MouseMove;
        ev.pos = pos;
        ev.delta = {md.x, md.y};
        ev.mods = mods;
        out.push_back(std::move(ev));
        g_prevMousePos = pos;
    }

    // 4. Mouse buttons (1=left, 2=middle, 3=right).
    constexpr int kRlButtons[3] = {MOUSE_BUTTON_LEFT, MOUSE_BUTTON_MIDDLE, MOUSE_BUTTON_RIGHT};
    for (int i = 0; i < 3; ++i)
    {
        const bool down = IsMouseButtonDown(kRlButtons[i]);
        if (down != g_prevMouse[i])
        {
            InputEvent ev;
            ev.type = down ? InputEvent::Type::MouseDown : InputEvent::Type::MouseUp;
            ev.button = i + 1;
            ev.pos = pos;
            ev.mods = mods;
            out.push_back(std::move(ev));
            g_prevMouse[i] = down;
        }
    }

    // 5. Mouse wheel.
    const Vector2 wheel = GetMouseWheelMoveV();
    if (wheel.x != 0.0f || wheel.y != 0.0f)
    {
        InputEvent ev;
        ev.type = InputEvent::Type::MouseWheel;
        ev.pos = pos;
        ev.wheel = {wheel.x, wheel.y};
        ev.mods = mods;
        out.push_back(std::move(ev));
    }

    return out;
}

} // namespace bq::client
