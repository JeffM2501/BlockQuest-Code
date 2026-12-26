#pragma once
// The player's keys (Stage 17 milestone 4, docs/SETTINGS.md#keys): one table of actions, each with a
// default key and room for a second one. Free of SDL: a key is a place on the keyboard (SDL's scancode,
// which is the USB one), so the defaults keep their places on every layout; the client names them by
// what is printed there. Saved in settings.json with the options (Settings.h).
#include "bq/core/Types.h"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

enum class KeyAction : u8
{
    // Moving
    Forward,
    Back,
    Left,
    Right,
    Jump,
    Sprint,
    Dive,
    Camera,
    // Fighting
    NextTarget,
    Block,
    Dodge,
    Bar1, // the action bar, left to right: Bar1 + n
    Bar2,
    Bar3,
    Bar4,
    Bar5,
    Bar6,
    Bar7,
    Bar8,
    Bar9,
    Bar10,
    Bar11,
    Bar12,
    // The world
    Interact,
    PickUp,
    Stations,
    Chat,
    ChatCommand,
    Fly,
    // Windows
    Inventory,
    Character,
    Skills,
    Actions,
    Crafting,
    Quests,
    WorldMap,
    Minimap,
    Social,
    Company,
    StatsStrip,
    Count
};
inline constexpr size_t kKeyActionCount = static_cast<size_t>(KeyAction::Count);
inline constexpr int kBarKeyCount = 12;

// Keys are scancodes below this; mouse buttons are kMouseKeys + SDL's button number. The left and right
// buttons look, select and attack, so only the others can be bound.
inline constexpr u16 kMouseKeys = 512;

enum KeyMods : u8
{
    kModShift = 1,
    kModCtrl = 2,
    kModAlt = 4,
};

struct KeyBind
{
    u16 key = 0; // 0: none
    u8 mods = 0; // KeyMods held with it
    explicit operator bool() const { return key != 0; }
    bool operator==(const KeyBind&) const = default;
};

struct KeyActionDef
{
    KeyAction action;
    std::string_view id;    // in settings.json and in {key:id}
    std::string_view group; // the heading in the window
    std::string_view label;
    KeyBind def, def2;
    bool held = false; // works as long as it is down: takes no Shift, Ctrl or Alt with it
};

std::span<const KeyActionDef> keyActionTable(); // kKeyActionCount long, indexed by KeyAction
const KeyActionDef& keyActionDef(KeyAction a);
std::optional<KeyAction> findKeyAction(std::string_view id);

bool isModifierKey(u16 key); // Shift, Ctrl or Alt, left or right
bool canBindKey(u16 key);    // a known key that isn't kept for something else (Esc)

// A key's name on a US keyboard: "E", "Shift", "Keypad 1", "Mouse 4". It is what the file holds.
std::string keyName(u16 key);
// "Shift+P"; "" for none. `name` names the key itself: the client's own knows the keyboard's layout.
using KeyNamer = std::function<std::string(u16)>;
std::string bindName(KeyBind b, const KeyNamer& name = keyName);
std::string shortBindName(KeyBind b, const KeyNamer& name = keyName); // for the action bar: "S-1", "N7", "M4"
std::optional<KeyBind> parseBind(std::string_view text);              // a bindName; "" is no key

class KeyBinds
{
public:
    static constexpr int kSlots = 2; // a key and a second key

    KeyBinds();

    KeyBind get(KeyAction a, int slot = 0) const { return m_binds[static_cast<size_t>(a)][static_cast<size_t>(slot)]; }
    KeyBind first(KeyAction a) const; // the key, or the second one if that is all there is

    // Gives an action a key. Whatever had it loses it, and is returned (so the window can say so).
    std::optional<KeyAction> set(KeyAction a, int slot, KeyBind b);
    void clear(KeyAction a, int slot) { set(a, slot, {}); }
    void reset(); // to the defaults

    // The action of a key pressed with these modifiers. A bind made with modifiers wins; otherwise a
    // plain one works whatever else is held, so the action bar works while sprinting.
    std::optional<KeyAction> find(u16 key, u8 mods) const;
    bool uses(KeyAction a, u16 key) const; // on either key, whatever the modifiers
    bool isDefault(KeyAction a) const;

    // The names of its keys: "V or F5"; "" for none.
    std::string names(KeyAction a, const KeyNamer& name = keyName) const;

    // settings.json's "keys": only what differs from the defaults, {id: [key, second]}. Reading brings
    // the rest to the defaults, except a default key that another action was given.
    std::vector<std::pair<std::string, std::array<std::string, kSlots>>> changed() const;
    void load(const std::vector<std::pair<std::string, std::array<std::string, kSlots>>>& entries, std::vector<std::string>* warnings = nullptr);

    bool operator==(const KeyBinds&) const = default;

private:
    std::array<std::array<KeyBind, kSlots>, kKeyActionCount> m_binds{};
};

// Puts the player's keys into a text: "Press {key:interact}" is "Press E". "Inventory ({key:inventory})"
// loses the brackets and all if the action has no key; elsewhere such a key reads "no key". Unknown
// names are left as they are (test_keybinds.cpp finds them in the shipped files).
std::string expandKeys(std::string_view text, const KeyBinds& binds, const KeyNamer& name = keyName);

} // namespace bq
