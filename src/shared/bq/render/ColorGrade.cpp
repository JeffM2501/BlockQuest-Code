#include "bq/render/ColorGrade.h"

#include <nlohmann/json.hpp>

#include <format>

namespace bq
{

using json = nlohmann::json;

namespace
{

bool readFloat(const json& j, const char* key, float lo, float hi, float& out, std::string& err)
{
    const auto it = j.find(key);
    if (it == j.end()) return true;
    if (!it->is_number())
    {
        err = std::format("grading.json: '{}' must be a number", key);
        return false;
    }
    const float v = it->get<float>();
    if (!(v >= lo && v <= hi))
    {
        err = std::format("grading.json: '{}' is {}, must be {}..{}", key, v, lo, hi);
        return false;
    }
    out = v;
    return true;
}

// A colour: [r, g, b], or one number for all three.
bool readColor(const json& j, const char* key, float lo, float hi, glm::vec3& out, std::string& err)
{
    const auto it = j.find(key);
    if (it == j.end()) return true;
    glm::vec3 v;
    if (it->is_number()) v = glm::vec3(it->get<float>());
    else if (it->is_array() && it->size() == 3 && (*it)[0].is_number() && (*it)[1].is_number() && (*it)[2].is_number())
        v = {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
    else
    {
        err = std::format("grading.json: '{}' must be [r, g, b] or a number", key);
        return false;
    }
    for (int c = 0; c < 3; ++c)
        if (!(v[c] >= lo && v[c] <= hi))
        {
            err = std::format("grading.json: '{}' has {}, each must be {}..{}", key, v[c], lo, hi);
            return false;
        }
    out = v;
    return true;
}

} // namespace

bool parseColorGrade(const std::string& text, ColorGrade& out, std::string& err)
{
    const auto j = json::parse(text, nullptr, false, true); // comments allowed
    if (!j.is_object())
    {
        err = "grading.json: not a JSON object";
        return false;
    }
    static constexpr const char* kKeys[] = {"exposure", "white_balance", "contrast", "saturation", "curve", "lift", "gamma", "gain", "vignette"};
    for (const auto& [key, value] : j.items())
    {
        bool known = key.starts_with("_"); // "_comment" etc.
        for (const char* k : kKeys) known = known || key == k;
        if (!known)
        {
            err = std::format("grading.json: unknown key '{}'", key);
            return false;
        }
    }
    ColorGrade g;
    if (!readFloat(j, "exposure", -4.0f, 4.0f, g.exposure, err)) return false;
    if (!readColor(j, "white_balance", 0.0f, 4.0f, g.whiteBalance, err)) return false;
    if (!readFloat(j, "contrast", 0.25f, 4.0f, g.contrast, err)) return false;
    if (!readFloat(j, "saturation", 0.0f, 3.0f, g.saturation, err)) return false;
    if (!readColor(j, "lift", -0.5f, 0.5f, g.lift, err)) return false;
    if (!readFloat(j, "gamma", 0.2f, 5.0f, g.gamma, err)) return false;
    if (!readColor(j, "gain", 0.0f, 4.0f, g.gain, err)) return false;
    if (!readFloat(j, "vignette", 0.0f, 1.0f, g.vignette, err)) return false;
    if (const auto it = j.find("curve"); it != j.end())
    {
        const std::string c = it->is_string() ? it->get<std::string>() : "";
        if (c == "aces") g.curve = ToneCurve::Aces;
        else if (c == "neutral") g.curve = ToneCurve::Neutral;
        else
        {
            err = "grading.json: 'curve' must be \"aces\" or \"neutral\"";
            return false;
        }
    }
    out = g;
    return true;
}

} // namespace bq
