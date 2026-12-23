#pragma once
// Building an audit row's detail (Stage 16 milestone 9; GameServerAudit.cpp). Apart from
// GameServer.h, so that header needs no JSON.
#include "bq/items/Inventory.h"

#include <nlohmann/json.hpp>

#include <span>
#include <string>

namespace bq::sim
{
// Each item as what it was called then, with its id (and a piece of gear's uid, to follow one piece
// from hand to hand).
nlohmann::json auditItems(std::span<const SlotContent> items, const ItemDatabase& db);
std::string auditDetail(const nlohmann::json& object);
} // namespace bq::sim
