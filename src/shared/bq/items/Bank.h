#pragma once
// A character's personal bank (Stage 9; docs/ITEMS_AND_CRAFTING.md#bank): tabs of 36 slots, two
// to start and up to four bought with gold (game.json "bank"). Reached through a banker NPC in any
// town; the server owns it and sends BankState while the window is open.
//
// Slot references in bank actions and in the saved inventory rows: kBankBase + index (index
// 0 .. tabs x 36 - 1). Bag slots keep their own refs (0..35), so one BankMove names either side.
#include "bq/items/Inventory.h"

#include <array>
#include <string>

namespace bq
{

inline constexpr int kBankTabSlots = 36;
inline constexpr int kBankStartTabs = 2;
inline constexpr int kBankMaxTabs = 4;
inline constexpr int kBankBase = 1000;
inline constexpr int kBankSlots = kBankTabSlots * kBankMaxTabs; // storage for every tab
// Stage 12 milestone 10: a company vault has tabs of 36 too (game.json companies.vault_tabs, 1-4).
// Its slot refs in actions: kVaultBase + index, so one move names a bag slot or a vault slot.
inline constexpr int kVaultBase = 3000;
inline constexpr int kVaultMaxTabs = 4;
inline constexpr int kVaultMaxSlots = kBankTabSlots * kVaultMaxTabs;
inline bool isVaultRef(int ref) { return ref >= kVaultBase && ref < kVaultBase + kVaultMaxSlots; }

class Bank
{
public:
    int tabs() const { return m_tabs; }
    void setTabs(int tabs);
    int slots() const { return m_tabs * kBankTabSlots; } // usable slots
    // A usable slot ref (kBankBase + index below slots()).
    bool isBank(int ref) const { return ref >= kBankBase && ref < kBankBase + slots(); }
    static bool isBankRef(int ref) { return ref >= kBankBase && ref < kBankBase + kBankSlots; }

    const SlotContent& at(int ref) const { return m_slots[static_cast<size_t>(ref - kBankBase)]; }
    void set(int ref, SlotContent c) { m_slots[static_cast<size_t>(ref - kBankBase)] = std::move(c); }
    int used() const;

private:
    int m_tabs = kBankStartTabs;
    std::array<SlotContent, kBankSlots> m_slots;
};

// Moves `count` (0 = all) from one slot's contents to another's: into an empty slot, merging into
// the same kind of stack up to its max stack, or swapping with something else (whole stacks only).
// Changes nothing and returns an error if it can't.
std::string moveContents(SlotContent& from, SlotContent& to, u32 count, const ItemDatabase& db);

} // namespace bq
