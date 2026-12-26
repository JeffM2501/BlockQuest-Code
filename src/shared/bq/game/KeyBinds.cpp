#include "bq/game/KeyBinds.h"

#include <algorithm>
#include <iterator>

namespace bq
{

namespace
{

struct KeyNameRow
{
    u16 key;
    std::string_view name, brief = {}; // brief: on the action bar, where it differs
};

// Letters, digits and function keys are worked out (keyName); these are the rest.
constexpr KeyNameRow kNames[] = {
    {40, "Enter", "Ent"},
    {42, "Backspace", "Bksp"},
    {43, "Tab"},
    {44, "Space", "Spc"},
    {45, "-"},
    {46, "="},
    {47, "["},
    {48, "]"},
    {49, "\\"},
    {50, "#"},
    {51, ";"},
    {52, "'"},
    {53, "`"},
    {54, ","},
    {55, "."},
    {56, "/"},
    {57, "Caps Lock", "Caps"},
    {70, "Print Screen", "PrtS"},
    {71, "Scroll Lock", "ScrL"},
    {72, "Pause", "Paus"},
    {73, "Insert", "Ins"},
    {74, "Home"},
    {75, "Page Up", "PgUp"},
    {76, "Delete", "Del"},
    {77, "End"},
    {78, "Page Down", "PgDn"},
    {79, "Right", "Rt"},
    {80, "Left", "Lt"},
    {81, "Down", "Dn"},
    {82, "Up"},
    {83, "Num Lock", "NumL"},
    {84, "Keypad /", "N/"},
    {85, "Keypad *", "N*"},
    {86, "Keypad -", "N-"},
    {87, "Keypad +", "N+"},
    {88, "Keypad Enter", "NEnt"},
    {98, "Keypad 0", "N0"},
    {99, "Keypad .", "N."},
    {100, "Extra \\", "\\"},
    {101, "Menu"},
    {224, "Ctrl"},
    {225, "Shift", "Shft"},
    {226, "Left Alt", "Alt"},
    {228, "Right Ctrl", "RCtl"},
    {229, "Right Shift", "RSft"},
    {230, "Right Alt", "RAlt"},
    {kMouseKeys + 2, "Middle Mouse", "MM"},
    {kMouseKeys + 4, "Mouse 4", "M4"},
    {kMouseKeys + 5, "Mouse 5", "M5"},
};

constexpr u16 letter(char c) { return static_cast<u16>(4 + (c - 'A')); }
constexpr u16 digit(char c) { return static_cast<u16>(c == '0' ? 39 : 30 + (c - '1')); }
constexpr u16 fkey(int n) { return static_cast<u16>(57 + n); }

constexpr KeyActionDef row(KeyAction a, std::string_view id, std::string_view group, std::string_view label, KeyBind def, KeyBind def2 = {}, bool held = false)
{
    return {a, id, group, label, def, def2, held};
}
constexpr KeyActionDef held(KeyAction a, std::string_view id, std::string_view group, std::string_view label, u16 key)
{
    return {a, id, group, label, {key}, {}, true};
}

using enum KeyAction;
constexpr std::string_view kMoving = "Moving", kFighting = "Fighting", kWorld = "The world", kWindows = "Windows";

constexpr KeyActionDef kTable[] = {
    held(Forward, "forward", kMoving, "Forward", letter('W')),
    held(Back, "back", kMoving, "Back", letter('S')),
    held(Left, "left", kMoving, "Turn left", letter('A')),
    held(Right, "right", kMoving, "Turn right", letter('D')),
    held(Jump, "jump", kMoving, "Jump", 44),
    held(Sprint, "sprint", kMoving, "Sprint", 225),
    held(Dive, "dive", kMoving, "Dive, in water", 224),
    row(Camera, "camera", kMoving, "First or third person", {letter('V')}, {fkey(5)}),

    row(NextTarget, "next_target", kFighting, "Next enemy", {43}),
    held(Block, "block", kFighting, "Block", letter('Q')),
    row(Dodge, "dodge", kFighting, "Dodge, the way you're moving", {226}),
    row(Bar1, "bar_1", kFighting, "Action bar 1", {digit('1')}),
    row(Bar2, "bar_2", kFighting, "Action bar 2", {digit('2')}),
    row(Bar3, "bar_3", kFighting, "Action bar 3", {digit('3')}),
    row(Bar4, "bar_4", kFighting, "Action bar 4", {digit('4')}),
    row(Bar5, "bar_5", kFighting, "Action bar 5", {digit('5')}),
    row(Bar6, "bar_6", kFighting, "Action bar 6", {digit('6')}),
    row(Bar7, "bar_7", kFighting, "Action bar 7", {digit('7')}),
    row(Bar8, "bar_8", kFighting, "Action bar 8", {digit('8')}),
    row(Bar9, "bar_9", kFighting, "Action bar 9", {digit('9')}),
    row(Bar10, "bar_10", kFighting, "Action bar 10", {digit('0')}),
    row(Bar11, "bar_11", kFighting, "Action bar 11", {45}),
    row(Bar12, "bar_12", kFighting, "Action bar 12", {46}),

    row(Interact, "interact", kWorld, "Talk, gather, open, use", {letter('E')}),
    row(PickUp, "pick_up", kWorld, "Pick up something you placed", {letter('X')}),
    row(Stations, "stations", kWorld, "Place a crafting station", {letter('B')}),
    row(Chat, "chat", kWorld, "Chat", {40}, {88}),
    row(ChatCommand, "chat_command", kWorld, "Chat, starting a command", {56}),
    row(Fly, "fly", kWorld, "Fly, where the server allows it", {letter('F')}),

    row(Inventory, "inventory", kWindows, "Inventory", {letter('I')}),
    row(Character, "character", kWindows, "Character", {letter('P')}),
    row(Skills, "skills", kWindows, "Skills", {letter('P'), kModShift}),
    row(Actions, "actions", kWindows, "Actions and abilities", {letter('K')}),
    row(Crafting, "crafting", kWindows, "Crafting", {letter('C')}),
    row(Quests, "quests", kWindows, "Quests", {letter('J')}),
    row(WorldMap, "world_map", kWindows, "World map", {letter('M')}),
    row(Minimap, "minimap", kWindows, "Small map, shown or hidden", {letter('M'), kModShift}),
    row(Social, "social", kWindows, "Social: who is on, and friends", {letter('O')}),
    row(Company, "company", kWindows, "Company", {letter('G')}),
    row(StatsStrip, "stats_strip", kWindows, "Stats strip, shown or hidden", {fkey(1)}),
};
static_assert(std::size(kTable) == kKeyActionCount);
static_assert([]
{
    for (size_t i = 0; i < kKeyActionCount; ++i)
        if (static_cast<size_t>(kTable[i].action) != i) return false;
    return true;
}(), "kTable is in KeyAction's order");

constexpr std::pair<u8, std::string_view> kModNames[] = {{kModCtrl, "Ctrl+"}, {kModAlt, "Alt+"}, {kModShift, "Shift+"}};

} // namespace

std::span<const KeyActionDef> keyActionTable() { return kTable; }
const KeyActionDef& keyActionDef(KeyAction a) { return kTable[static_cast<size_t>(a)]; }

std::optional<KeyAction> findKeyAction(std::string_view id)
{
    for (const auto& d : kTable)
        if (d.id == id) return d.action;
    return std::nullopt;
}

bool isModifierKey(u16 key) { return key >= 224 && key <= 230 && key != 227; } // 227 is the Windows key

bool canBindKey(u16 key) { return !keyName(key).empty(); } // Esc has no name in the table

std::string keyName(u16 key)
{
    if (key >= 4 && key <= 29) return std::string(1, static_cast<char>('A' + key - 4));
    if (key >= 30 && key <= 38) return std::string(1, static_cast<char>('1' + key - 30));
    if (key == 39) return "0";
    if (key >= 58 && key <= 69) return "F" + std::to_string(key - 57);
    if (key >= 104 && key <= 115) return "F" + std::to_string(key - 104 + 13);
    if (key >= 89 && key <= 97) return "Keypad " + std::to_string(key - 88);
    for (const auto& r : kNames)
        if (r.key == key) return std::string(r.name);
    return {};
}

std::string bindName(KeyBind b, const KeyNamer& name)
{
    if (!b) return {};
    std::string s;
    for (const auto& [mod, text] : kModNames)
        if (b.mods & mod) s += text;
    return s + name(b.key);
}

std::string shortBindName(KeyBind b, const KeyNamer& name)
{
    if (!b) return {};
    std::string s;
    if (b.mods & kModCtrl) s += "C-";
    if (b.mods & kModAlt) s += "A-";
    if (b.mods & kModShift) s += "S-";
    if (b.key >= 89 && b.key <= 97) return s + "N" + std::to_string(b.key - 88);
    for (const auto& r : kNames)
        if (r.key == b.key && !r.brief.empty()) return s + std::string(r.brief);
    return s + name(b.key);
}

std::optional<KeyBind> parseBind(std::string_view text)
{
    KeyBind b;
    if (text.empty()) return b;
    for (const auto& [mod, prefix] : kModNames)
        if (text.size() > prefix.size() && text.starts_with(prefix))
        {
            b.mods |= mod;
            text.remove_prefix(prefix.size());
        }
    for (u16 k = 1; k < kMouseKeys + 8; ++k)
        if (keyName(k) == text)
        {
            b.key = k;
            return b;
        }
    return std::nullopt;
}

KeyBinds::KeyBinds() { reset(); }

void KeyBinds::reset()
{
    for (size_t i = 0; i < kKeyActionCount; ++i) m_binds[i] = {kTable[i].def, kTable[i].def2};
}

KeyBind KeyBinds::first(KeyAction a) const { return get(a, 0) ? get(a, 0) : get(a, 1); }

std::optional<KeyAction> KeyBinds::set(KeyAction a, int slot, KeyBind b)
{
    if (b && !canBindKey(b.key)) return std::nullopt;
    if (keyActionDef(a).held || isModifierKey(b.key) || !b) b.mods = 0;
    std::optional<KeyAction> lost;
    if (b)
        for (size_t i = 0; i < kKeyActionCount; ++i)
            for (auto& other : m_binds[i])
                if (other == b)
                {
                    other = {};
                    if (static_cast<KeyAction>(i) != a) lost = static_cast<KeyAction>(i);
                }
    m_binds[static_cast<size_t>(a)][static_cast<size_t>(slot)] = b;
    return lost;
}

std::optional<KeyAction> KeyBinds::find(u16 key, u8 mods) const
{
    if (!key) return std::nullopt;
    std::optional<KeyAction> plain;
    for (size_t i = 0; i < kKeyActionCount; ++i)
        for (const auto& b : m_binds[i])
        {
            if (b.key != key) continue;
            if (b.mods && b.mods == mods) return static_cast<KeyAction>(i);
            if (!b.mods) plain = static_cast<KeyAction>(i);
        }
    return plain;
}

bool KeyBinds::uses(KeyAction a, u16 key) const { return key && (get(a, 0).key == key || get(a, 1).key == key); }

bool KeyBinds::isDefault(KeyAction a) const { return get(a, 0) == keyActionDef(a).def && get(a, 1) == keyActionDef(a).def2; }

std::string KeyBinds::names(KeyAction a, const KeyNamer& name) const
{
    const std::string one = bindName(get(a, 0), name), two = bindName(get(a, 1), name);
    return one.empty() || two.empty() ? one + two : one + " or " + two;
}

std::vector<std::pair<std::string, std::array<std::string, KeyBinds::kSlots>>> KeyBinds::changed() const
{
    std::vector<std::pair<std::string, std::array<std::string, kSlots>>> out;
    for (const auto& d : kTable)
        if (!isDefault(d.action)) out.push_back({std::string(d.id), {bindName(get(d.action, 0)), bindName(get(d.action, 1))}});
    return out;
}

void KeyBinds::load(const std::vector<std::pair<std::string, std::array<std::string, kSlots>>>& entries, std::vector<std::string>* warnings)
{
    auto warn = [&](std::string w)
    {
        if (warnings) warnings->push_back(std::move(w));
    };
    reset();
    // The changed actions let go of their defaults first, so two that swapped keys both keep theirs.
    for (const auto& [id, keys] : entries)
        if (const auto a = findKeyAction(id)) m_binds[static_cast<size_t>(*a)] = {};
    for (const auto& [id, keys] : entries)
    {
        const auto a = findKeyAction(id);
        if (!a)
        {
            warn("unknown key action '" + id + "'");
            continue;
        }
        for (int slot = 0; slot < kSlots; ++slot)
        {
            const std::string& text = keys[static_cast<size_t>(slot)];
            const auto b = parseBind(text);
            if (!b) warn("keys." + id + ": there is no key '" + text + "'");
            else if (*b) set(*a, slot, *b);
        }
    }
}

std::string expandKeys(std::string_view text, const KeyBinds& binds, const KeyNamer& name)
{
    std::string out;
    constexpr std::string_view open = "{key:";
    for (;;)
    {
        const size_t at = text.find(open);
        const size_t end = at == std::string_view::npos ? at : text.find('}', at);
        if (end == std::string_view::npos) return out.append(text);
        const auto action = findKeyAction(text.substr(at + open.size(), end - at - open.size()));
        out += text.substr(0, at);
        text.remove_prefix(at);
        const size_t len = end - at + 1;
        const std::string key = action ? bindName(binds.first(*action), name) : std::string(text.substr(0, len));
        text.remove_prefix(len);
        if (!key.empty()) out += key;
        else if (out.ends_with('(') && text.starts_with(')'))
        {
            out.pop_back();
            text.remove_prefix(1);
            while (out.ends_with(' ')) out.pop_back();
        }
        else out += "no key";
    }
}

} // namespace bq
