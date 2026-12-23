#include <doctest.h>

#include "bq/game/Settings.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <set>

using namespace bq;

namespace
{

struct Folder
{
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "bq_test_settings";
    Folder()
    {
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~Folder()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write(const std::filesystem::path& f, const std::string& s) { std::ofstream(f, std::ios::binary) << s; }

} // namespace

TEST_CASE("Settings: the table is whole: every option has a tab, a name of its own and a default in range")
{
    std::set<std::string> names, tabs;
    for (const auto& t : settingsTabs()) tabs.insert(std::string(t.id));
    CHECK(optionTable().size() == kOptCount);
    for (const auto& d : optionTable())
    {
        const std::string name = std::string(d.tab) + "." + std::string(d.key);
        INFO(name);
        CHECK(tabs.contains(std::string(d.tab)));
        CHECK(names.insert(name).second);
        CHECK_FALSE(d.label.empty());
        CHECK_FALSE(d.help.empty());
        CHECK(d.def >= d.min);
        CHECK(d.def <= d.max);
        CHECK(d.step > 0.0f);
        CHECK((d.kind == OptKind::Choice) == !d.choices.empty());
        Settings s; // the default sits on a step, so the window shows what is in force
        s.set(d.opt, d.def);
        CHECK(s.get(d.opt) == doctest::Approx(d.def));
        CHECK_FALSE(s.text(d.opt).empty());
    }
    Settings s;
    CHECK(s.text(Opt::MusicVolume) == "70%");
    CHECK(s.text(Opt::ViewDistance) == "384 m");
    CHECK(s.text(Opt::CameraDistance) == "6.0 m");
    CHECK(s.text(Opt::WindowMode) == "Window");
    CHECK(s.choiceValue(Opt::FrameLimit) == 0.0f);
    s.set(Opt::FrameLimit, 2);
    CHECK(s.choiceValue(Opt::FrameLimit) == 60.0f);
}

TEST_CASE("Settings: saved and read back, every option")
{
    Folder f;
    const auto file = f.dir / "client" / "settings.json"; // its folder is made
    Settings a;
    CHECK(a.load(file) == Settings::Load::Missing);
    CHECK_FALSE(a.dirty());
    for (const auto& d : optionTable()) a.set(d.opt, d.def == d.max ? d.min : d.max); // nothing at its default
    CHECK(a.dirty());
    REQUIRE(a.save(file));
    CHECK_FALSE(a.dirty());
    CHECK_FALSE(std::filesystem::exists(f.dir / "client" / "settings.json.tmp"));

    Settings b;
    std::vector<std::string> warnings;
    REQUIRE(b.load(file, &warnings) == Settings::Load::Ok);
    CHECK(warnings.empty());
    for (const auto& d : optionTable())
    {
        INFO(d.key);
        CHECK(b.get(d.opt) == doctest::Approx(a.get(d.opt)));
        CHECK(b.get(d.opt) != d.def);
    }
    CHECK(b.dump() == a.dump());
    b.resetTab("sound");
    CHECK(b.get(Opt::MasterVolume) == 1.0f);
    CHECK(b.get(Opt::Fov) == a.get(Opt::Fov)); // the other tabs are left alone
}

TEST_CASE("Settings: unknown options, wrong kinds and numbers out of range")
{
    Settings s;
    std::vector<std::string> w;
    REQUIRE(s.parse(R"({ "sound": { "master": 7, "music": "loud", "effects": 0.333, "bass": 1 }, "smell": { "a": 1 }, "display": 4,
        "controls": { "camera": "sideways", "invert_y": true, "camera_distance": -3 } })",
        &w));
    CHECK(s.get(Opt::MasterVolume) == 1.0f);                       // brought into range
    CHECK(s.get(Opt::MusicVolume) == doctest::Approx(0.7f));       // the default
    CHECK(s.get(Opt::EffectsVolume) == doctest::Approx(0.35f));    // to the nearest step
    CHECK(s.get(Opt::FirstPerson) == 0.0f);
    CHECK(s.on(Opt::InvertY));
    CHECK(s.get(Opt::CameraDistance) == 1.5f);
    CHECK(w.size() == 7); // master, music, bass, smell, display, camera, camera_distance
    CHECK_FALSE(s.parse("[1, 2]"));
    CHECK(s.on(Opt::InvertY)); // a refused text changes nothing
    s.set(Opt::Fov, std::numeric_limits<float>::quiet_NaN());
    CHECK(s.get(Opt::Fov) == 70.0f);
}

TEST_CASE("Settings: a damaged file gives the defaults and is kept beside")
{
    Folder f;
    const auto file = f.dir / "settings.json";
    for (const char* text : {"{ \"sound\": { \"master\": 0.2", ""})
    {
        write(file, text);
        Settings s;
        CHECK(s.load(file) == Settings::Load::Damaged);
        CHECK(s.get(Opt::MasterVolume) == 1.0f);
        CHECK_FALSE(std::filesystem::exists(file));
        std::ifstream bad(f.dir / "settings.json.bad", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(bad), {}) == text);
    }
    Settings s;
    REQUIRE(s.save(file)); // and the next one is good
    CHECK(s.load(file) == Settings::Load::Ok);
}

TEST_CASE("Settings: a flag wins over the saved value for its run, and is never saved")
{
    Settings s;
    REQUIRE(s.parse(R"({ "sound": { "master": 0.5 }, "display": { "view_distance": 6 } })"));
    s.hold(Opt::MasterVolume, 0.0f);
    s.hold(Opt::ViewDistance, 24.0f); // further than the window offers
    CHECK(s.get(Opt::MasterVolume) == 0.0f);
    CHECK(s.get(Opt::ViewDistance) == 24.0f);
    CHECK_FALSE(s.dirty());
    const auto j = nlohmann::json::parse(s.dump());
    CHECK(j["sound"]["master"].get<double>() == 0.5);
    CHECK(j["display"]["view_distance"].get<double>() == 6.0);
    // The player's own change ends the flag's hold.
    CHECK(s.set(Opt::MasterVolume, 0.8f));
    CHECK(s.get(Opt::MasterVolume) == doctest::Approx(0.8f));
    CHECK_FALSE(s.held(Opt::MasterVolume));
    CHECK(s.held(Opt::ViewDistance));
    CHECK(s.dirty());
}
