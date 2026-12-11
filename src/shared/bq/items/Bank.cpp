#include "bq/items/Bank.h"

#include <algorithm>

namespace bq
{

void Bank::setTabs(int tabs) { m_tabs = std::clamp(tabs, kBankStartTabs, kBankMaxTabs); }

int Bank::used() const
{
    int n = 0;
    for (int i = 0; i < slots(); ++i) n += std::holds_alternative<std::monostate>(m_slots[static_cast<size_t>(i)]) ? 0 : 1;
    return n;
}

std::string moveContents(SlotContent& from, SlotContent& to, u32 count, const ItemDatabase& db)
{
    if (std::holds_alternative<std::monostate>(from)) return "Nothing there";
    if (&from == &to) return {};
    auto* src = std::get_if<ItemStack>(&from);
    const u32 n = src ? (count == 0 || count >= src->count ? src->count : count) : 1;
    if (std::holds_alternative<std::monostate>(to))
    {
        if (src && n < src->count)
        {
            to = ItemStack{src->item, src->variant, n};
            src->count -= n;
        }
        else
        {
            to = std::move(from);
            from = std::monostate{};
        }
        return {};
    }
    auto* dst = std::get_if<ItemStack>(&to);
    if (src && dst && src->sameKind(*dst))
    {
        const u32 room = db.maxStack(src->item) > dst->count ? db.maxStack(src->item) - dst->count : 0;
        const u32 moved = std::min(room, n);
        if (moved == 0) return "That stack is full";
        dst->count += moved;
        src->count -= moved;
        if (src->count == 0) from = std::monostate{};
        return {};
    }
    if (src && n < src->count) return "Can't split onto another item";
    std::swap(from, to);
    return {};
}

} // namespace bq
