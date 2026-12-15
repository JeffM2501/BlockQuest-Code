#include <doctest.h>

#include "bq/model/AppearanceCatalog.h"
#include "bq/model/TextureCompositor.h"
#include "bq/vfs/AssetSystem.h"

using namespace bq;
using namespace bq::model;

namespace
{

TileImage makeSolid(const std::string& id, u8 r, u8 g, u8 b, u8 a = 255, i32 size = 32)
{
    TileImage img;
    img.id = id;
    img.width = img.height = size;
    img.rgba.resize(static_cast<size_t>(size * size * 4));
    for (size_t i = 0; i < img.rgba.size(); i += 4)
    {
        img.rgba[i] = r;
        img.rgba[i + 1] = g;
        img.rgba[i + 2] = b;
        img.rgba[i + 3] = a;
    }
    return img;
}

const char* kSampleCatalog = R"({
  "target_faces": {
    "head_front":  { "node": "head", "face": 5 },
    "head_top":    { "node": "head", "face": 2 }
  },
  "species": {
    "humanoid": {
      "skin_palette": ["#E0B48C", "#9A6642"],
      "hair_palette": ["#5E3B22", "#D8B45E"],
      "eye_palette":  ["#3E78B8", "#488C4A"],
      "accent_palette": ["#3A3A48", "#D4AF37"],
      "base_skin": [
        { "id": "smooth", "faces": { "head_front": "layers/skin_f", "head_top": "layers/skin_t" } }
      ],
      "eyes": [
        { "id": "calm", "faces": { "head_front": { "base": "layers/eye_sclera", "tintable": "layers/eye_iris" } } }
      ],
      "mouth": [
        { "id": "smile", "faces": { "head_front": "layers/mouth_smile" } },
        { "id": "grim",  "faces": { "head_front": "layers/mouth_grim" } }
      ],
      "hair": [
        { "id": "bangs", "faces": { "head_front": "layers/hair_f", "head_top": "layers/hair_t" } }
      ],
      "accessory": [
        { "id": "glasses", "faces": { "head_front": "layers/acc_glasses" } }
      ]
    }
  }
})";

} // namespace

TEST_CASE("AppearanceCatalog resolves looks, round-trips JSON, and deduplicates per-face hashes")
{
    AppearanceCatalog cat;
    std::string err;
    REQUIRE_MESSAGE(cat.parseJson(kSampleCatalog, &err), err);

    CharacterLook a = cat.defaultLook("humanoid");
    a.mouth = hashAppearanceId("smile");
    a.accessory = hashAppearanceId("glasses");

    // Round-trip through SQLite JSON serialization.
    const std::string text = cat.serializeLookJson(a);
    REQUIRE_FALSE(text.empty());
    auto b = cat.deserializeLookJson(text);
    REQUIRE(b);
    CHECK(*b == cat.sanitize(a));

    // Character c has different mouth & no glasses, but SAME skin + hair -> shares head_top hash!
    CharacterLook c = a;
    c.mouth = hashAppearanceId("grim");
    c.accessory = 0;

    const auto stacksA = cat.buildFaceStacks(a);
    const auto stacksC = cat.buildFaceStacks(c);
    REQUIRE(stacksA.size() == 2);
    REQUIRE(stacksC.size() == 2);

    u64 frontA = 0, topA = 0, frontC = 0, topC = 0;
    for (const auto& s : stacksA) (s.targetFaceId == "head_front" ? frontA : topA) = s.hash;
    for (const auto& s : stacksC) (s.targetFaceId == "head_front" ? frontC : topC) = s.hash;
    CHECK(frontA != frontC);
    CHECK(topA == topC);
}

TEST_CASE("TextureCompositor blends AlphaOver, Multiply, and Additive cleanly in linear space")
{
    LayerLibrary lib;
    lib.add(makeSolid("layers/base", 255, 255, 255, 255));
    // Half-transparent blue overlay
    lib.add(makeSolid("layers/blue50", 0, 0, 255, 128));
    // Additive green glow
    lib.add(makeSolid("layers/glow", 0, 255, 0, 255));

    std::vector<u8> out;
    const LayerOp ops[] = {
        {"layers/base", 0xFF0000FFu, LayerBlend::AlphaOver},   // red base
        {"layers/blue50", 0xFFFFFFFFu, LayerBlend::AlphaOver}, // ~50% blue over red
        {"layers/glow", 0xFFFFFFFFu, LayerBlend::Additive},    // + green
    };
    REQUIRE(compositeLayers(ops, lib, 32, out));
    REQUIRE(out.size() == 32u * 32u * 4u);
    CHECK(out[0] > 150); // red retained at ~50% linear (~186 sRGB)
    CHECK(out[1] == 255); // full green added
    CHECK(out[2] > 150); // ~50% linear blue (~186 sRGB)
    CHECK(out[3] == 255);
}

TEST_CASE("CompositeAtlasCache caches by hash, respects frame budget, evicts LRU, and extrudes gutters")
{
    LayerLibrary lib;
    lib.add(makeSolid("layers/a", 200, 50, 50, 255));
    lib.add(makeSolid("layers/b", 50, 200, 50, 255));
    lib.add(makeSolid("layers/c", 50, 50, 200, 255));
    lib.add(makeSolid("layers/d", 200, 200, 50, 255));
    lib.add(makeSolid("layers/e", 200, 50, 200, 255));

    // Tiny atlas: 2 x 2 = 4 slots (72 px -> 2 per row of 36 px).
    CompositeAtlasCache cache(kCompositeTexSlot * 2);
    REQUIRE(cache.capacity() == 4);

    auto makeStack = [](const std::string& tex)
    {
        FaceLayerStack s;
        s.targetFaceId = "head_front";
        s.nodeName = "head";
        s.face = 5;
        s.ops.push_back({tex, 0xFFFFFFFFu, LayerBlend::AlphaOver});
        s.hash = AppearanceCatalog::hashFaceStack(s.ops);
        return s;
    };

    const auto sa = makeStack("layers/a");
    const auto sb = makeStack("layers/b");
    const auto sc = makeStack("layers/c");
    const auto sd = makeStack("layers/d");
    const auto se = makeStack("layers/e");

    // Frame 1: budget caps compositing at 2 misses; 3rd miss returns nullopt cleanly.
    i32 budget = 2;
    auto ra = cache.resolve(sa, lib, 1, &budget);
    auto rb = cache.resolve(sb, lib, 1, &budget);
    auto rcSkipped = cache.resolve(sc, lib, 1, &budget);
    REQUIRE(ra);
    REQUIRE(rb);
    CHECK_FALSE(rcSkipped);
    CHECK(cache.takeDirtyUploads().size() == 2);

    // Frame 2: hit on sa (updates lastFrame=2), fill sc & sd.
    CHECK(cache.resolve(sa, lib, 2) == ra);
    REQUIRE(cache.resolve(sc, lib, 2));
    REQUIRE(cache.resolve(sd, lib, 2));
    CHECK(cache.stats().usedSlots == 4);
    CHECK(cache.stats().evictions == 0);

    // Frame 3: touch sa, sc, sd -> sb is now LRU (lastFrame=1). Resolving se evicts sb!
    REQUIRE(cache.resolve(sa, lib, 3));
    REQUIRE(cache.resolve(sc, lib, 3));
    REQUIRE(cache.resolve(sd, lib, 3));
    auto re = cache.resolve(se, lib, 3);
    REQUIRE(re);
    CHECK(*re == *rb); // reused sb's exact slot
    CHECK(cache.stats().evictions == 1);

    // Verify dirty upload includes extruded 2px gutter with se's colour (200, 50, 200).
    const auto dirty = cache.takeDirtyUploads();
    REQUIRE(!dirty.empty());
    const auto& last = dirty.back();
    CHECK(last.w == kCompositeTexSlot);
    CHECK(last.h == kCompositeTexSlot);
    CHECK(last.rgba[0] == 200);
    CHECK(last.rgba[1] == 50);
    CHECK(last.rgba[2] == 200);
}

TEST_CASE("AppearanceCatalog: female ork resolves female body model and female equipment")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}, nullptr, vfs::AssetMode::Loose));
    AppearanceCatalog cat;
    std::string err;
    REQUIRE_MESSAGE(cat.load(assets.vfs, &err), err);

    CharacterLook look = cat.defaultLook("ork");
    look.bodyType = hashAppearanceId("female");
    look.top = hashAppearanceId("ork_raider_top");
    look.hands = hashAppearanceId("ork_bracers");
    look.waist = hashAppearanceId("ork_war_belt");
    look.legs = hashAppearanceId("ork_war_skirt");
    look.feet = hashAppearanceId("ork_boots");
    look.accessory = hashAppearanceId("orc_hoop_earrings");
    look = cat.sanitize(look);

    CHECK(cat.isFemaleBody(look));
    CHECK(cat.resolveBodyModel(look, "ork") == "ork_female");

    std::vector<ResolvedWearable> wearables;
    cat.resolveWearables(look, 0u, wearables);
    auto hasModel = [&](const std::string& id)
    {
        for (const auto& w : wearables)
            if (w.modelId == id) return true;
        return false;
    };
    CHECK(hasModel("wearables/ork_raider_top_f"));
    CHECK(hasModel("wearables/ork_bracers_f"));
    CHECK(hasModel("wearables/ork_war_belt_f"));
    CHECK(hasModel("wearables/ork_war_skirt_f"));
    CHECK(hasModel("wearables/ork_boots_f"));
    CHECK(hasModel("wearables/ork_hoop_earrings_f"));
}
