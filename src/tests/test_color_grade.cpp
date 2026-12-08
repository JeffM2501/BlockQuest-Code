// Colour grade settings (docs/RENDERING_GRADE.md): assets:/render/grading.json.
#include <doctest.h>

#include "bq/render/ColorGrade.h"
#include "bq/vfs/AssetSystem.h"

using namespace bq;

TEST_CASE("Colour grade settings: defaults, every key, and bad values")
{
    ColorGrade g;
    std::string err;
    REQUIRE(parseColorGrade("{}", g, err));
    CHECK(g.exposure == 0.0f);
    CHECK(g.contrast == 1.0f);
    CHECK(g.curve == ToneCurve::Aces);
    CHECK(g.gain == glm::vec3(1.0f));

    REQUIRE(parseColorGrade(R"({ "_comment": "x", "exposure": -0.5, "white_balance": [1.0, 0.95, 0.9], "contrast": 1.1,
        "saturation": 1.2, "curve": "neutral", "lift": 0.02, "gamma": 0.9, "gain": [1, 1, 1.05], "vignette": 0.2 })",
        g, err));
    CHECK(g.exposure == -0.5f);
    CHECK(g.whiteBalance == glm::vec3(1.0f, 0.95f, 0.9f));
    CHECK(g.contrast == doctest::Approx(1.1f));
    CHECK(g.saturation == doctest::Approx(1.2f));
    CHECK(g.curve == ToneCurve::Neutral);
    CHECK(g.lift == glm::vec3(0.02f)); // one number for all three channels
    CHECK(g.gamma == doctest::Approx(0.9f));
    CHECK(g.gain.b == doctest::Approx(1.05f));
    CHECK(g.vignette == doctest::Approx(0.2f));

    // Errors leave the grade unchanged and say what's wrong.
    const ColorGrade before = g;
    CHECK_FALSE(parseColorGrade(R"({ "saturaton": 1.2 })", g, err));
    CHECK(err.find("saturaton") != std::string::npos);
    CHECK_FALSE(parseColorGrade(R"({ "gamma": 0 })", g, err));
    CHECK(err.find("gamma") != std::string::npos);
    CHECK_FALSE(parseColorGrade(R"({ "curve": "filmic" })", g, err));
    CHECK_FALSE(parseColorGrade(R"({ "lift": [0, 0] })", g, err));
    CHECK_FALSE(parseColorGrade(R"({ "exposure": "bright" })", g, err));
    CHECK_FALSE(parseColorGrade("[1, 2]", g, err));
    CHECK(g.exposure == before.exposure);
    CHECK(g.curve == before.curve);
}

TEST_CASE("The shipped grading.json is valid")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    const auto text = assets.vfs.readText("assets:/render/grading.json");
    REQUIRE(text);
    ColorGrade g;
    std::string err;
    CHECK_MESSAGE(parseColorGrade(*text, g, err), err);
}
