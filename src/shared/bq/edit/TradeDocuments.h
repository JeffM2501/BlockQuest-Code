#pragma once
// Editing cores for the Editor's Market and Vendors tabs (Stage 13 milestone 12;
// docs/TOOLS_EDITOR.md): the NPC market's basket (assets/data/market/*.json) and a vendors file
// (assets/data/vendors/*.json), each held as JSON so keys the tab doesn't know survive, with undo
// through EditDocument.
#include "bq/edit/EditDocument.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bq
{
class BlockRegistry;
class CombatDatabase;
class ItemDatabase;
namespace vfs
{
class Vfs;
}
} // namespace bq

namespace bq::edit
{

using TradeJson = nlohmann::ordered_json;

// The basket: { "basket": [ {item, variant, lot, daily_volume}, ... ] }.
class BasketDocument : public EditDocument<TradeJson>
{
public:
    void newFile();                                       // an empty basket
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    std::string save() const;                             // one entry per line (LF, trailing newline)

    size_t size() const;
    const TradeJson& entry(size_t i) const;
    // "coal", "hilt:oak"
    static std::string keyOf(const TradeJson& entry);
    // False when that item (and variant) is in the basket already.
    bool add(const std::string& item, const std::string& variant, u32 lot, u32 dailyVolume);
    bool remove(size_t i);
    bool move(size_t i, int delta);
    // A key ("lot", "daily_volume", "item", "variant"); a null value removes it. Edits with the same
    // non-zero mergeKey in a row are one undo step. False when nothing changed.
    bool set(size_t i, const std::string& key, const TradeJson& value, u64 mergeKey = 0);

    // What the game would refuse it for (empty: it loads), with the game's reader.
    std::vector<std::string> problems(const ItemDatabase& items) const;
};

// A vendors file: { "vendors": [ {id, name, creature, ...}, ... ] }. The tab edits a vendor's
// trade terms; other keys pass through.
class VendorDocument : public EditDocument<TradeJson>
{
public:
    bool load(std::string_view text, std::string* error);
    std::string save() const; // one line of keys per vendor, one line per item it sells

    std::vector<std::string> vendorIds() const;
    const TradeJson* vendor(const std::string& id) const;
    // A vendor key ("prefers", "prefer_rate", "sell_rate", ...); a null value removes it.
    bool set(const std::string& id, const std::string& key, const TradeJson& value, u64 mergeKey = 0);

    // What the game would refuse it for: every item, loot and vendors file in `vfs` except
    // `self` (this file's assets:/ name) and this text, through the item database's checks, and
    // each vendor's creature must be an npc.
    std::vector<std::string> problems(const vfs::Vfs& vfs, const std::string& self, const BlockRegistry* blocks, const CombatDatabase& combat) const;
};

// What a vendor's "prefers" can name: item categories, gear kinds, material categories and every
// item tag in `items`, sorted.
std::vector<std::string> tradeKindOptions(const ItemDatabase& items);

} // namespace bq::edit
