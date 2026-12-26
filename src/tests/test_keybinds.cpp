// The player's keys (Stage 17 milestone 4): the table, changing keys, settings.json, texts that name
// them, and a search of the shipped texts for key names written out.
#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/game/Settings.h"
#include "bq/ui/Ui.h"
#include "bq/vfs/AssetSystem.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>

using namespace bq;

namespace
{

u16 keyOf(const char* name)
{
    const auto b = parseBind(name);
    REQUIRE_MESSAGE(b, name);
    return b->key;
}

std::string read(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

} // namespace

TEST_CASE("Keys: the defaults are the keys the game always had, each used once")
{
    const std::pair<const char*, const char*> expected[] = {{"forward", "W"}, {"back", "S"}, {"left", "A"}, {"right", "D"}, {"jump", "Space"}, {"sprint", "Shift"},
        {"dive", "Ctrl"}, {"camera", "V or F5"}, {"next_target", "Tab"}, {"block", "Q"}, {"dodge", "Left Alt"}, {"bar_1", "1"}, {"bar_2", "2"}, {"bar_3", "3"},
        {"bar_4", "4"}, {"bar_5", "5"}, {"bar_6", "6"}, {"bar_7", "7"}, {"bar_8", "8"}, {"bar_9", "9"}, {"bar_10", "0"}, {"bar_11", "-"}, {"bar_12", "="},
        {"interact", "E"}, {"pick_up", "X"}, {"stations", "B"}, {"chat", "Enter or Keypad Enter"}, {"chat_command", "/"}, {"fly", "F"}, {"inventory", "I"},
        {"character", "P"}, {"skills", "Shift+P"}, {"actions", "K"}, {"crafting", "C"}, {"quests", "J"}, {"world_map", "M"}, {"minimap", "Shift+M"},
        {"social", "O"}, {"company", "G"}, {"stats_strip", "F1"}};
    CHECK(std::size(expected) == kKeyActionCount);
    const KeyBinds keys;
    for (const auto& [id, name] : expected)
    {
        const auto a = findKeyAction(id);
        REQUIRE_MESSAGE(a, id);
        CHECK(keys.names(*a) == name);
        CHECK(keys.isDefault(*a));
        CHECK_FALSE(keyActionDef(*a).label.empty());
    }
    std::set<std::pair<u16, u8>> used;
    for (const auto& d : keyActionTable())
        for (const KeyBind b : {d.def, d.def2})
            if (b) CHECK_MESSAGE(used.insert({b.key, b.mods}).second, d.id);
    CHECK(keys.changed().empty());
}

TEST_CASE("Keys: names are told apart and read back")
{
    std::set<std::string> names;
    int known = 0;
    for (u16 k = 0; k < kMouseKeys + 8; ++k)
    {
        const std::string n = keyName(k);
        CHECK(canBindKey(k) == !n.empty());
        if (n.empty()) continue;
        ++known;
        CHECK_MESSAGE(names.insert(n).second, n);
        for (const u8 mods : {u8{0}, u8{1}, u8{2}, u8{4}, u8{7}})
            CHECK_MESSAGE((parseBind(bindName({k, mods})) == KeyBind{k, mods}), n);
        CHECK(shortBindName({k, 0}).size() <= 4);
    }
    CHECK(known > 100);
    CHECK_FALSE(canBindKey(41));             // Esc closes things, always
    CHECK_FALSE(canBindKey(kMouseKeys + 1)); // the left and right buttons look and select
    CHECK_FALSE(canBindKey(kMouseKeys + 3));
    CHECK_FALSE(parseBind("Banana"));
    CHECK_FALSE(parseBind("Shift+"));
    CHECK(shortBindName({keyOf("1"), kModShift}) == "S-1");
    CHECK(shortBindName({keyOf("Mouse 4"), 0}) == "M4");
    CHECK(shortBindName({keyOf("Keypad 7"), kModCtrl}) == "C-N7");
}

TEST_CASE("Keys: a changed key works, and whatever had it loses it")
{
    KeyBinds k;
    CHECK(k.find(keyOf("E"), 0) == KeyAction::Interact);
    CHECK_FALSE(k.set(KeyAction::Interact, 0, {keyOf("R"), 0})); // free
    CHECK(k.find(keyOf("R"), 0) == KeyAction::Interact);
    CHECK_FALSE(k.find(keyOf("E"), 0));
    CHECK(k.uses(KeyAction::Interact, keyOf("R")));

    // Taken: Inventory's key goes to Quests.
    CHECK(k.set(KeyAction::Quests, 1, {keyOf("I"), 0}) == KeyAction::Inventory);
    CHECK(k.find(keyOf("I"), 0) == KeyAction::Quests);
    CHECK(k.find(keyOf("J"), 0) == KeyAction::Quests); // its first key still works
    CHECK_FALSE(k.first(KeyAction::Inventory));
    // An action's own key moved to its other slot is no conflict, and isn't there twice.
    CHECK_FALSE(k.set(KeyAction::Quests, 0, {keyOf("I"), 0}));
    CHECK(k.names(KeyAction::Quests) == "I");

    // Shift, Ctrl and Alt: a bind with them wins, else the plain one works whatever is held.
    CHECK(k.find(keyOf("P"), kModShift) == KeyAction::Skills);
    CHECK(k.find(keyOf("P"), 0) == KeyAction::Character);
    CHECK(k.find(keyOf("P"), kModCtrl) == KeyAction::Character);
    CHECK(k.find(keyOf("1"), kModShift) == KeyAction::Bar1); // while sprinting
    CHECK(k.find(keyOf("Shift"), kModShift) == KeyAction::Sprint);
    CHECK_FALSE(k.set(KeyAction::Bar12, 0, {keyOf("1"), kModCtrl}));
    CHECK(k.find(keyOf("1"), kModCtrl) == KeyAction::Bar12);
    CHECK(k.find(keyOf("1"), 0) == KeyAction::Bar1);
    k.set(KeyAction::Jump, 1, {keyOf("Mouse 4"), kModCtrl}); // held keys take none
    CHECK((k.get(KeyAction::Jump, 1) == KeyBind{keyOf("Mouse 4"), 0}));

    k.set(KeyAction::Jump, 0, {41, 0}); // Esc: refused
    CHECK(k.get(KeyAction::Jump).key == keyOf("Space"));
    k.clear(KeyAction::Jump, 0);
    CHECK(k.names(KeyAction::Jump) == "Mouse 4");
    k.reset();
    CHECK((k == KeyBinds()));
}

TEST_CASE("Keys: kept in settings.json, only the changed ones")
{
    Settings a;
    CHECK(a.dump().find("\"keys\": {}") != std::string::npos);
    KeyBinds k;
    k.set(KeyAction::Interact, 0, {keyOf("J"), 0}); // Quests loses its key
    k.set(KeyAction::Inventory, 1, {keyOf("B"), kModShift});
    const KeyBind fwd = k.get(KeyAction::Forward), back = k.get(KeyAction::Back); // swapped
    k.set(KeyAction::Forward, 0, back);
    k.set(KeyAction::Back, 0, fwd);
    a.setKeys(k);
    CHECK(a.dirty());
    CHECK(k.changed().size() == 5);
    Settings b;
    std::vector<std::string> w;
    REQUIRE(b.parse(a.dump(), &w));
    CHECK(w.empty());
    CHECK((b.keys() == k));
    CHECK_FALSE(b.dirty());
    b.resetTab("controls");
    CHECK((b.keys() == k));
    b.resetTab("keys");
    CHECK((b.keys() == KeyBinds()));

    // Written by hand: a key another action has by default is taken from it; nonsense is named.
    REQUIRE(b.parse(R"({ "keys": { "interact": ["K"], "dance": ["L", ""], "jump": ["Banana", "Mouse 5"], "block": 4 } })", &w));
    CHECK(w.size() == 3);
    CHECK(b.keys().find(keyOf("K"), 0) == KeyAction::Interact);
    CHECK_FALSE(b.keys().first(KeyAction::Actions));
    CHECK(b.keys().names(KeyAction::Jump) == "Mouse 5");
    CHECK(b.keys().isDefault(KeyAction::Block));
}

TEST_CASE("Keys: texts name the player's own key, on the screens too")
{
    KeyBinds k;
    CHECK(expandKeys("Press {key:interact}, or {key:skills}.", k) == "Press E, or Shift+P.");
    k.set(KeyAction::Interact, 0, {keyOf("R"), 0});
    CHECK(expandKeys("Press {key:interact}", k) == "Press R");
    CHECK(expandKeys("Press {key:interact}", k, [](u16)
    { return std::string("Ü"); }) == "Press Ü"); // the layout's own name
    k.clear(KeyAction::Inventory, 0);
    CHECK(expandKeys("Inventory ({key:inventory})", k) == "Inventory");
    CHECK(expandKeys("Press {key:inventory} now", k) == "Press no key now");
    CHECK(expandKeys("{key:nonsense} {key:", k) == "{key:nonsense} {key:");

    ui::Ui ui;
    std::string err;
    const auto text = [&](const char* id)
    { return ui.screen("t")->find(id)->text; };
    const char* const screen = R"js({ "name": "t", "root": { "type": "panel", "children": [
        { "id": "a", "type": "label", "text": "Press {key:interact}" }, { "id": "b", "type": "label", "text": "{key:quests}" },
        { "id": "c", "type": "button", "text": "Bag", "tooltip": "Bag ({key:inventory})" } ] } })js";
    REQUIRE_MESSAGE(ui.setScreen(screen, &err), err);
    CHECK(text("a") == "Press E"); // the defaults, until the game says
    ui.screen("t")->find("b")->text = "3 quests"; // a binding wrote its own
    ui.setKeyText([k](std::string_view s)
    { return expandKeys(s, k); });
    CHECK(text("a") == "Press R");
    CHECK(text("b") == "3 quests");
    CHECK(ui.screen("t")->find("c")->tooltip == "Bag");
    ui.setKeyText([](std::string_view s)
    { return expandKeys(s, KeyBinds()); });
    CHECK(text("a") == "Press E");
    CHECK(ui.screen("t")->find("c")->tooltip == "Bag (I)");
}

TEST_CASE("Keys: no shipped text has a key written out: they say {key:...}, and name real actions")
{
    // What such a text looks like: "(I)", "(Shift+P)", "(F1)", "Press E", "hold Q", "E: open", "Click / E".
    // Esc, Enter in a text box, the mouse, "shift" while clicking and the developer keys F2 and F3 are fixed, so they may be named.
    const std::regex fixed(R"re(\((Shift\+|Ctrl\+|Alt\+)?([A-Z]|F(1|[4-9]|1[0-2]))( or [A-Za-z]+)?\)|\b([Pp]ress|[Hh]old|[Hh]it) ([A-Z]|F(1|[4-9]|1[0-2]))\b|(^|["/ ])[A-Z]: [a-z]|\b(Shift|Ctrl|Alt)\+[A-Z]\b)re");
    const std::regex quoted(R"re("((?:[^"\\]|\\.)*)")re"), named(R"re(\{key:([^}]*)\})re");
    CHECK(std::regex_search("Inventory (I)", fixed));
    CHECK(std::regex_search("A bite! Press E", fixed));
    CHECK(std::regex_search("E: open mailbox", fixed));
    CHECK(std::regex_search("Skills (Shift+P)", fixed));
    CHECK_FALSE(std::regex_search("Inventory ({key:inventory}), Close (Esc)", fixed));

    vfs::AssetSystem ws;
    REQUIRE(vfs::initAssetSystem(ws, CommandLine{}));
    const std::filesystem::path assets = ws.paths.assetsRoot, code = assets.parent_path() / "code" / "src";
    int files = 0, names = 0;
    for (const auto& dir : {assets / "ui" / "screens", assets / "data", code / "client", code / "shared" / "bq" / "sim", code / "shared" / "bq" / "game"})
    {
        if (!std::filesystem::exists(dir)) continue;
        for (const auto& e : std::filesystem::recursive_directory_iterator(dir))
        {
            const auto ext = e.path().extension();
            if (ext != ".json" && ext != ".cpp" && ext != ".h") continue;
            ++files;
            std::istringstream lines(read(e.path()));
            int n = 0;
            for (std::string line; std::getline(lines, line);)
            {
                ++n;
                const size_t slashes = line.starts_with("//") ? 0 : line.find(" //"); // comments may
                if (ext != ".json" && slashes != std::string::npos) line.resize(slashes);
                for (std::sregex_iterator it(line.begin(), line.end(), quoted), end; it != end; ++it)
                {
                    const std::string text = (*it)[1];
                    CHECK_MESSAGE(!std::regex_search(text, fixed), e.path().filename().string() << ":" << n << ": \"" << text << "\" names a key: use {key:...}");
                    for (std::sregex_iterator k(text.begin(), text.end(), named); k != end; ++k, ++names)
                        CHECK_MESSAGE(findKeyAction((*k)[1].str()), e.path().filename().string() << ":" << n << ": no key action '" << (*k)[1].str() << "'");
                }
            }
        }
    }
    CHECK(files > 100);
    CHECK(names > 40);
}
