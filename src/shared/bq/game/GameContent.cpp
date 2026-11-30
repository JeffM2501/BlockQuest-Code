#include "bq/game/GameContent.h"

#include "bq/core/Hash.h"
#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

namespace bq {

std::optional<GameContent> loadGameContent(const vfs::Vfs& vfs, std::string* error) {
    auto fail = [&](std::string msg) -> std::optional<GameContent> {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };

    GameContent content;
    auto gameJson = vfs.readText("assets:/data/game.json");
    if (!gameJson) return fail("missing assets:/data/game.json");
    std::string err;
    auto cfg = parseGameConfig(*gameJson, &err);
    if (!cfg) return fail(err);
    content.config = *cfg;

    for (const auto& path : vfs.list("assets:/data/blocks")) {
        if (!path.ends_with(".json")) continue;
        auto res = parseBlockDefs(vfs.readText(path).value_or(""));
        if (!res.ok()) return fail(path + ": " + res.errors.front());
        content.blocks.insert(content.blocks.end(), res.items.begin(), res.items.end());
    }
    for (const auto& path : vfs.list("assets:/data/items")) {
        if (!path.ends_with(".json")) continue;
        auto res = parseItemDefs(vfs.readText(path).value_or(""));
        if (!res.ok()) return fail(path + ": " + res.errors.front());
        content.items.insert(content.items.end(), res.items.begin(), res.items.end());
    }

    u64 h = fnv1a64(std::string_view("bq-content-v1"));
    for (const auto& path : vfs.list("assets:/data")) {
        auto bytes = vfs.read(path);
        if (!bytes) continue;
        h = fnv1a64(path, h);
        h = fnv1a64(*bytes, h);
        ++content.dataFileCount;
    }
    content.contentHash = h;

    BQ_LOG_INFO("content", "loaded '{}': {} blocks, {} items, {} data files, hash {:016x}", content.config.name,
                content.blocks.size(), content.items.size(), content.dataFileCount, content.contentHash);
    return content;
}

} // namespace bq
