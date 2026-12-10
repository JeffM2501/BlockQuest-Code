#include "bq/model/AppearanceCatalog.h"

#include "bq/vfs/Vfs.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <format>

namespace bq::model
{

using json = nlohmann::json;

u32 hashAppearanceId(std::string_view s)
{
    if (s.empty() || s == "none") return 0u;
    u32 h = 0x811c9dc5u;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 0x01000193u;
    }
    return h == 0u ? 1u : h;
}

namespace
{

u32 parseHexRgba(std::string_view s, u32 fallback = 0xFFFFFFFFu)
{
    if (!s.empty() && s.front() == '#') s.remove_prefix(1);
    if (s.size() != 6 && s.size() != 8) return fallback;
    u32 v = 0;
    for (char c : s)
    {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<u32>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<u32>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<u32>(c - 'A' + 10);
        else return fallback;
    }
    return s.size() == 6 ? ((v << 8) | 0xFFu) : v;
}

std::string formatHexRgb(u32 rgba)
{
    return std::format("#{:06X}", (rgba >> 8) & 0xFFFFFFu);
}

LayerBlend parseBlend(std::string_view s)
{
    if (s == "multiply") return LayerBlend::Multiply;
    if (s == "additive" || s == "add") return LayerBlend::Additive;
    return LayerBlend::AlphaOver;
}

TintSource parseTint(std::string_view s, TintSource fallback)
{
    if (s == "none") return TintSource::None;
    if (s == "skin") return TintSource::Skin;
    if (s == "hair") return TintSource::Hair;
    if (s == "eye" || s == "eyes") return TintSource::Eye;
    if (s == "accent") return TintSource::Accent;
    return fallback;
}

std::vector<u32> parsePalette(const json& obj, const char* key, std::initializer_list<u32> fallback)
{
    std::vector<u32> out;
    if (auto it = obj.find(key); it != obj.end() && it->is_array())
        for (const auto& v : *it)
            if (v.is_string()) out.push_back(parseHexRgba(v.get<std::string>()));
    if (out.empty()) out.assign(fallback.begin(), fallback.end());
    return out;
}

std::vector<LayerPartDef> parseCategory(const json& sp, const char* key, TintSource defaultTint)
{
    std::vector<LayerPartDef> out;
    auto it = sp.find(key);
    if (it == sp.end() || !it->is_array()) return out;
    for (const auto& entry : *it)
    {
        if (!entry.is_object()) continue;
        LayerPartDef p;
        p.id = entry.value("id", std::string());
        if (p.id.empty()) continue;
        p.hash = hashAppearanceId(p.id);
        p.displayName = entry.value("name", p.id);
        const TintSource partTint = parseTint(entry.value("tint", std::string()), defaultTint);
        const LayerBlend partBlend = parseBlend(entry.value("blend", std::string()));
        if (auto fit = entry.find("faces"); fit != entry.end() && fit->is_object())
        {
            for (auto& [fk, fv] : fit->items())
            {
                FaceTextureRef ref;
                ref.blend = partBlend;
                ref.tint = partTint;
                if (fv.is_string())
                {
                    if (partTint == TintSource::None) ref.base = fv.get<std::string>();
                    else ref.tintable = fv.get<std::string>();
                }
                else if (fv.is_object())
                {
                    ref.base = fv.value("base", std::string());
                    ref.tintable = fv.value("tintable", std::string());
                    if (fv.contains("blend")) ref.blend = parseBlend(fv.value("blend", std::string()));
                    if (fv.contains("tint")) ref.tint = parseTint(fv.value("tint", std::string()), partTint);
                }
                if (!ref.base.empty() || !ref.tintable.empty()) p.faces[fk] = std::move(ref);
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

const LayerPartDef* findPart(const std::vector<LayerPartDef>& list, u32 hash, bool fallbackFirst)
{
    if (hash != 0u)
        for (const auto& p : list)
            if (p.hash == hash) return &p;
    if (fallbackFirst && !list.empty()) return &list.front();
    return nullptr;
}

std::string partIdByHash(const std::vector<LayerPartDef>& list, u32 hash)
{
    if (hash == 0u) return "none";
    for (const auto& p : list)
        if (p.hash == hash) return p.id;
    return "none";
}

u32 nextRand(u32& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

u32 pickColor(const std::vector<u32>& pal, u32& rng, u32 fallback)
{
    if (pal.empty()) return fallback;
    return pal[nextRand(rng) % pal.size()];
}

u32 pickWeighted(const std::vector<WeightedLayerId>& pool, u32& rng, u32 fallback)
{
    if (pool.empty()) return fallback;
    int total = 0;
    for (const auto& w : pool) total += std::max(1, w.weight);
    int r = static_cast<int>(nextRand(rng) % static_cast<u32>(total));
    for (const auto& w : pool)
    {
        r -= std::max(1, w.weight);
        if (r < 0) return w.hash;
    }
    return pool.back().hash;
}

std::vector<WeightedLayerId> parseWeighted(const json& obj, const char* key)
{
    std::vector<WeightedLayerId> out;
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_array()) return out;
    for (const auto& v : *it)
    {
        if (v.is_string())
        {
            const std::string id = v.get<std::string>();
            out.push_back({id, hashAppearanceId(id), 1});
        }
        else if (v.is_object())
        {
            const std::string id = v.value("id", std::string());
            const int w = std::max(1, v.value("w", v.value("weight", 1)));
            out.push_back({id, hashAppearanceId(id), w});
        }
    }
    return out;
}

u32 resolveTintColor(TintSource src, const CharacterLook& look)
{
    switch (src)
    {
        case TintSource::Skin: return look.skinColor;
        case TintSource::Hair: return look.hairColor;
        case TintSource::Eye: return look.eyeColor;
        case TintSource::Accent: return look.accentColor;
        default: return 0xFFFFFFFFu;
    }
}

} // namespace

void AppearanceCatalog::clear()
{
    m_targetFaces.clear();
    m_faceIndex.clear();
    m_species.clear();
    m_speciesByHash.clear();
}

bool AppearanceCatalog::load(const vfs::Vfs& vfs, std::string* error)
{
    auto text = vfs.readText("assets:/data/appearance/layers.json");
    if (!text)
    {
        if (error) *error = "assets:/data/appearance/layers.json not found";
        return false;
    }
    return parseJson(*text, error);
}

bool AppearanceCatalog::parseJson(std::string_view text, std::string* error)
{
    clear();
    json root;
    try
    {
        root = json::parse(text.begin(), text.end());
    }
    catch (const std::exception& e)
    {
        if (error) *error = std::string("layers.json parse error: ") + e.what();
        return false;
    }
    if (!root.is_object())
    {
        if (error) *error = "layers.json root must be an object";
        return false;
    }

    if (auto tf = root.find("target_faces"); tf != root.end() && tf->is_object())
    {
        for (auto& [k, v] : tf->items())
        {
            if (!v.is_object()) continue;
            TargetFaceDef d;
            d.id = k;
            d.node = v.value("node", std::string("head"));
            d.face = static_cast<u8>(std::clamp(v.value("face", 5), 0, 5));
            m_faceIndex[d.id] = m_targetFaces.size();
            m_targetFaces.push_back(std::move(d));
        }
    }
    // Sensible defaults if omitted.
    if (m_targetFaces.empty())
    {
        const TargetFaceDef defaults[] = {
            {"head_front", "head", 5},
            {"head_back", "head", 4},
            {"head_top", "head", 2},
            {"head_side_r", "head", 0},
            {"head_side_l", "head", 1},
        };
        for (const auto& d : defaults)
        {
            m_faceIndex[d.id] = m_targetFaces.size();
            m_targetFaces.push_back(d);
        }
    }

    if (auto spObj = root.find("species"); spObj != root.end() && spObj->is_object())
    {
        for (auto& [k, v] : spObj->items())
        {
            if (!v.is_object()) continue;
            SpeciesAppearanceDef s;
            s.id = k;
            s.hash = hashAppearanceId(k);
            s.skinPalette = parsePalette(v, "skin_palette", {0xE0B48CFFu});
            s.hairPalette = parsePalette(v, "hair_palette", {0x5E3B22FFu});
            s.eyePalette = parsePalette(v, "eye_palette", {0x4E392CFFu});
            s.accentPalette = parsePalette(v, "accent_palette", {0x3A3A48FFu});

            s.baseSkin = parseCategory(v, "base_skin", TintSource::Skin);
            s.complexion = parseCategory(v, "complexion", TintSource::None);
            s.marking = parseCategory(v, "marking", TintSource::Accent);
            s.eyes = parseCategory(v, "eyes", TintSource::Eye);
            s.brows = parseCategory(v, "brows", TintSource::Hair);
            s.mouth = parseCategory(v, "mouth", TintSource::None);
            s.facialHair = parseCategory(v, "facial_hair", TintSource::Hair);
            s.hair = parseCategory(v, "hair", TintSource::Hair);
            s.accessory = parseCategory(v, "accessory", TintSource::Accent);

            m_speciesByHash[s.hash] = m_species.size();
            m_species.push_back(std::move(s));
        }
    }
    return !m_species.empty();
}

const SpeciesAppearanceDef* AppearanceCatalog::species(std::string_view id) const
{
    return speciesByHash(hashAppearanceId(id));
}

const SpeciesAppearanceDef* AppearanceCatalog::speciesByHash(u32 h) const
{
    auto it = m_speciesByHash.find(h);
    return it == m_speciesByHash.end() ? nullptr : &m_species[it->second];
}

CharacterLook AppearanceCatalog::defaultLook(std::string_view speciesId) const
{
    CharacterLook out;
    const SpeciesAppearanceDef* sp = species(speciesId);
    if (!sp && !m_species.empty()) sp = &m_species.front();
    if (!sp) return out;
    out.species = sp->hash;
    out.skinColor = sp->skinPalette.front();
    out.hairColor = sp->hairPalette.front();
    out.eyeColor = sp->eyePalette.front();
    out.accentColor = sp->accentPalette.front();
    if (!sp->baseSkin.empty()) out.baseSkin = sp->baseSkin.front().hash;
    if (!sp->eyes.empty()) out.eyes = sp->eyes.front().hash;
    if (!sp->brows.empty()) out.brows = sp->brows.front().hash;
    if (!sp->mouth.empty()) out.mouth = sp->mouth.front().hash;
    if (!sp->hair.empty()) out.hair = sp->hair.front().hash;
    return out;
}

CharacterLook AppearanceCatalog::randomLook(std::string_view speciesId, u32 seed) const
{
    CharacterLook out = defaultLook(speciesId);
    const SpeciesAppearanceDef* sp = speciesByHash(out.species);
    if (!sp) return out;
    u32 rng = seed ? seed : 0x9E3779B9u;
    nextRand(rng);
    out.skinColor = pickColor(sp->skinPalette, rng, out.skinColor);
    out.hairColor = pickColor(sp->hairPalette, rng, out.hairColor);
    out.eyeColor = pickColor(sp->eyePalette, rng, out.eyeColor);
    out.accentColor = pickColor(sp->accentPalette, rng, out.accentColor);
    auto pickFrom = [&](const std::vector<LayerPartDef>& list) -> u32
    { return list.empty() ? 0u : list[nextRand(rng) % list.size()].hash; };
    out.baseSkin = pickFrom(sp->baseSkin);
    out.complexion = (nextRand(rng) % 3 == 0) ? pickFrom(sp->complexion) : 0u;
    out.marking = (nextRand(rng) % 4 == 0) ? pickFrom(sp->marking) : 0u;
    out.eyes = pickFrom(sp->eyes);
    out.brows = pickFrom(sp->brows);
    out.mouth = pickFrom(sp->mouth);
    out.facialHair = (nextRand(rng) % 3 == 0) ? pickFrom(sp->facialHair) : 0u;
    out.hair = pickFrom(sp->hair);
    out.accessory = (nextRand(rng) % 3 == 0) ? pickFrom(sp->accessory) : 0u;
    out.accessory2 = 0u;
    return out;
}

CharacterLook AppearanceCatalog::resolveRule(const CreatureAppearanceRule& rule, u32 seed) const
{
    const SpeciesAppearanceDef* sp = speciesByHash(rule.speciesHash);
    if (!sp) sp = species(rule.species);
    CharacterLook out = sp ? defaultLook(sp->id) : CharacterLook{};
    if (!sp) return out;
    u32 rng = seed ? seed : 0xA5A55A5Au;
    nextRand(rng);
    out.skinColor = pickColor(rule.skinColors.empty() ? sp->skinPalette : rule.skinColors, rng, out.skinColor);
    out.hairColor = pickColor(rule.hairColors.empty() ? sp->hairPalette : rule.hairColors, rng, out.hairColor);
    out.eyeColor = pickColor(rule.eyeColors.empty() ? sp->eyePalette : rule.eyeColors, rng, out.eyeColor);
    out.accentColor = pickColor(rule.accentColors.empty() ? sp->accentPalette : rule.accentColors, rng, out.accentColor);

    out.baseSkin = pickWeighted(rule.baseSkin, rng, out.baseSkin);
    out.complexion = pickWeighted(rule.complexion, rng, 0u);
    out.marking = pickWeighted(rule.marking, rng, 0u);
    out.eyes = pickWeighted(rule.eyes, rng, out.eyes);
    out.brows = pickWeighted(rule.brows, rng, out.brows);
    out.mouth = pickWeighted(rule.mouth, rng, out.mouth);
    out.facialHair = pickWeighted(rule.facialHair, rng, 0u);
    out.hair = pickWeighted(rule.hair, rng, out.hair);
    out.accessory = pickWeighted(rule.accessory, rng, 0u);
    out.accessory2 = pickWeighted(rule.accessory2, rng, 0u);
    return sanitize(out);
}

CharacterLook AppearanceCatalog::sanitize(const CharacterLook& in) const
{
    const SpeciesAppearanceDef* sp = speciesByHash(in.species);
    if (!sp && !m_species.empty()) sp = &m_species.front();
    if (!sp) return in;
    CharacterLook out = in;
    out.species = sp->hash;
    // Force opaque alpha on tint colors.
    out.skinColor |= 0xFFu;
    out.hairColor |= 0xFFu;
    out.eyeColor |= 0xFFu;
    out.accentColor |= 0xFFu;
    auto checkReq = [&](const std::vector<LayerPartDef>& list, u32 h) -> u32
    {
        if (const LayerPartDef* p = findPart(list, h, true)) return p->hash;
        return 0u;
    };
    auto checkOpt = [&](const std::vector<LayerPartDef>& list, u32 h) -> u32
    {
        if (h == 0u) return 0u;
        if (const LayerPartDef* p = findPart(list, h, false)) return p->hash;
        return 0u;
    };
    out.baseSkin = checkReq(sp->baseSkin, out.baseSkin);
    out.complexion = checkOpt(sp->complexion, out.complexion);
    out.marking = checkOpt(sp->marking, out.marking);
    out.eyes = checkReq(sp->eyes, out.eyes);
    out.brows = checkOpt(sp->brows, out.brows);
    out.mouth = checkReq(sp->mouth, out.mouth);
    out.facialHair = checkOpt(sp->facialHair, out.facialHair);
    out.hair = checkOpt(sp->hair, out.hair);
    out.accessory = checkOpt(sp->accessory, out.accessory);
    out.accessory2 = checkOpt(sp->accessory, out.accessory2);
    if (out.accessory2 == out.accessory) out.accessory2 = 0u;
    return out;
}

std::string AppearanceCatalog::serializeLookJson(const CharacterLook& in) const
{
    const CharacterLook look = sanitize(in);
    const SpeciesAppearanceDef* sp = speciesByHash(look.species);
    if (!sp) return {};
    json j;
    j["species"] = sp->id;
    j["skin_color"] = formatHexRgb(look.skinColor);
    j["hair_color"] = formatHexRgb(look.hairColor);
    j["eye_color"] = formatHexRgb(look.eyeColor);
    j["accent_color"] = formatHexRgb(look.accentColor);
    j["base_skin"] = partIdByHash(sp->baseSkin, look.baseSkin);
    j["complexion"] = partIdByHash(sp->complexion, look.complexion);
    j["marking"] = partIdByHash(sp->marking, look.marking);
    j["eyes"] = partIdByHash(sp->eyes, look.eyes);
    j["brows"] = partIdByHash(sp->brows, look.brows);
    j["mouth"] = partIdByHash(sp->mouth, look.mouth);
    j["facial_hair"] = partIdByHash(sp->facialHair, look.facialHair);
    j["hair"] = partIdByHash(sp->hair, look.hair);
    j["accessory"] = partIdByHash(sp->accessory, look.accessory);
    j["accessory2"] = partIdByHash(sp->accessory, look.accessory2);
    return j.dump();
}

std::optional<CharacterLook> AppearanceCatalog::deserializeLookJson(std::string_view jsonText) const
{
    if (jsonText.empty()) return std::nullopt;
    json j;
    try
    {
        j = json::parse(jsonText.begin(), jsonText.end());
    }
    catch (...)
    {
        return std::nullopt;
    }
    if (!j.is_object()) return std::nullopt;
    const std::string spId = j.value("species", std::string("humanoid"));
    CharacterLook out = defaultLook(spId);
    out.species = hashAppearanceId(spId);
    if (j.contains("skin_color") && j["skin_color"].is_string()) out.skinColor = parseHexRgba(j["skin_color"].get<std::string>(), out.skinColor);
    if (j.contains("hair_color") && j["hair_color"].is_string()) out.hairColor = parseHexRgba(j["hair_color"].get<std::string>(), out.hairColor);
    if (j.contains("eye_color") && j["eye_color"].is_string()) out.eyeColor = parseHexRgba(j["eye_color"].get<std::string>(), out.eyeColor);
    if (j.contains("accent_color") && j["accent_color"].is_string()) out.accentColor = parseHexRgba(j["accent_color"].get<std::string>(), out.accentColor);
    auto readId = [&](const char* k, u32& dst)
    {
        if (j.contains(k) && j[k].is_string()) dst = hashAppearanceId(j[k].get<std::string>());
    };
    readId("base_skin", out.baseSkin);
    readId("complexion", out.complexion);
    readId("marking", out.marking);
    readId("eyes", out.eyes);
    readId("brows", out.brows);
    readId("mouth", out.mouth);
    readId("facial_hair", out.facialHair);
    readId("hair", out.hair);
    readId("accessory", out.accessory);
    readId("accessory2", out.accessory2);
    return sanitize(out);
}

u64 AppearanceCatalog::hashFaceStack(const std::vector<LayerOp>& ops)
{
    u64 h = 0xcbf29ce484222325ull;
    auto mixByte = [&](u8 b)
    {
        h ^= b;
        h *= 0x100000001b3ull;
    };
    for (const auto& op : ops)
    {
        for (unsigned char c : op.textureId) mixByte(c);
        mixByte(0xFFu);
        mixByte(static_cast<u8>((op.tint >> 24) & 0xFFu));
        mixByte(static_cast<u8>((op.tint >> 16) & 0xFFu));
        mixByte(static_cast<u8>((op.tint >> 8) & 0xFFu));
        mixByte(static_cast<u8>(op.tint & 0xFFu));
        mixByte(static_cast<u8>(op.blend));
    }
    return h == 0ull ? 1ull : h;
}

std::vector<FaceLayerStack> AppearanceCatalog::buildFaceStacks(const CharacterLook& in) const
{
    std::vector<FaceLayerStack> out;
    const CharacterLook look = sanitize(in);
    const SpeciesAppearanceDef* sp = speciesByHash(look.species);
    if (!sp) return out;

    // Canonical Z-order from bottom to top!
    const LayerPartDef* ordered[] = {
        findPart(sp->baseSkin, look.baseSkin, true),
        findPart(sp->complexion, look.complexion, false),
        findPart(sp->marking, look.marking, false),
        findPart(sp->eyes, look.eyes, true),
        findPart(sp->brows, look.brows, false),
        findPart(sp->mouth, look.mouth, true),
        findPart(sp->facialHair, look.facialHair, false),
        findPart(sp->hair, look.hair, false),
        findPart(sp->accessory, look.accessory, false),
        findPart(sp->accessory, look.accessory2, false),
    };

    for (const TargetFaceDef& tf : m_targetFaces)
    {
        FaceLayerStack stack;
        stack.targetFaceId = tf.id;
        stack.nodeName = tf.node;
        stack.face = tf.face;
        for (const LayerPartDef* part : ordered)
        {
            if (!part) continue;
            auto it = part->faces.find(tf.id);
            if (it == part->faces.end()) continue;
            const FaceTextureRef& ref = it->second;
            if (!ref.base.empty())
                stack.ops.push_back({ref.base, 0xFFFFFFFFu, ref.blend});
            if (!ref.tintable.empty())
                stack.ops.push_back({ref.tintable, resolveTintColor(ref.tint, look), ref.blend});
        }
        if (!stack.ops.empty())
        {
            stack.hash = hashFaceStack(stack.ops);
            out.push_back(std::move(stack));
        }
    }
    return out;
}

CreatureAppearanceRule parseCreatureAppearanceRule(std::string_view jsonObjText)
{
    CreatureAppearanceRule r;
    if (jsonObjText.empty()) return r;
    json j;
    try
    {
        j = json::parse(jsonObjText.begin(), jsonObjText.end());
    }
    catch (...)
    {
        return r;
    }
    if (!j.is_object()) return r;
    r.species = j.value("species", std::string());
    r.speciesHash = hashAppearanceId(r.species);
    auto readColors = [&](const char* key)
    {
        std::vector<u32> out;
        if (auto it = j.find(key); it != j.end() && it->is_array())
            for (const auto& v : *it)
                if (v.is_string()) out.push_back(parseHexRgba(v.get<std::string>()));
        return out;
    };
    r.skinColors = readColors("skin_colors");
    r.hairColors = readColors("hair_colors");
    r.eyeColors = readColors("eye_colors");
    r.accentColors = readColors("accent_colors");

    r.baseSkin = parseWeighted(j, "base_skin");
    r.complexion = parseWeighted(j, "complexion");
    r.marking = parseWeighted(j, "marking");
    r.eyes = parseWeighted(j, "eyes");
    r.brows = parseWeighted(j, "brows");
    r.mouth = parseWeighted(j, "mouth");
    r.facialHair = parseWeighted(j, "facial_hair");
    r.hair = parseWeighted(j, "hair");
    r.accessory = parseWeighted(j, "accessory");
    r.accessory2 = parseWeighted(j, "accessory2");
    return r;
}

} // namespace bq::model
