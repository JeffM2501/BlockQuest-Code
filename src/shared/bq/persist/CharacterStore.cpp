#include "bq/persist/CharacterStore.h"

#include "bq/core/Log.h"
#include "bq/core/Sha256.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <sstream>

namespace bq::persist
{

std::string foldName(std::string_view name)
{
    std::string s(name);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string hashAccountKey(std::string_view saltHex, std::span<const u8> key)
{
    std::vector<u8> buf(saltHex.begin(), saltHex.end());
    buf.insert(buf.end(), key.begin(), key.end());
    const auto d = sha256(buf);
    return toHex(d);
}

namespace store
{

namespace
{

constexpr const char* kSchemaV6 = R"SQL(
ALTER TABLE characters ADD COLUMN has_bind INTEGER NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN bind_x REAL NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN bind_y REAL NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN bind_z REAL NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN bind_name TEXT NOT NULL DEFAULT '';
ALTER TABLE characters ADD COLUMN recall_ready_at INTEGER NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN explored BLOB NOT NULL DEFAULT x'';
ALTER TABLE characters ADD COLUMN towns_visited TEXT NOT NULL DEFAULT '';
)SQL";

// Part of v6 too; also run on databases that earlier Stage 10 builds took to v6 without it.
constexpr const char* kSkillsTable = R"SQL(
CREATE TABLE IF NOT EXISTS character_skills (
    account TEXT NOT NULL,
    skill   TEXT NOT NULL,
    xp      INTEGER NOT NULL,
    PRIMARY KEY (account, skill)
);
CREATE TABLE IF NOT EXISTS character_recipes (
    account TEXT NOT NULL,
    recipe  TEXT NOT NULL,
    PRIMARY KEY (account, recipe)
);
)SQL";

// Stage 11: standing with each faction (docs/FACTIONS.md#reputation).
constexpr const char* kSchemaV7 = R"SQL(
CREATE TABLE IF NOT EXISTS character_reputation (
    account  TEXT NOT NULL,
    faction  TEXT NOT NULL,
    standing INTEGER NOT NULL,
    PRIMARY KEY (account, faction)
);
)SQL";

// Stage 12: friends and ignore lists, per account (docs/SOCIAL.md#friends-and-ignore). `seq`
// keeps the order they were added.
constexpr const char* kSchemaV8 = R"SQL(
CREATE TABLE IF NOT EXISTS friends (
    account TEXT NOT NULL,
    friend  TEXT NOT NULL,
    seq     INTEGER NOT NULL,
    PRIMARY KEY (account, friend)
);
CREATE TABLE IF NOT EXISTS ignores (
    account TEXT NOT NULL,
    ignored TEXT NOT NULL,
    seq     INTEGER NOT NULL,
    PRIMARY KEY (account, ignored)
);
)SQL";

constexpr const char* kSchemaV9 = R"SQL(
CREATE TABLE IF NOT EXISTS mail (
    id          INTEGER PRIMARY KEY,
    recipient   TEXT NOT NULL,
    sender      TEXT NOT NULL,
    sender_name TEXT NOT NULL,
    subject     TEXT NOT NULL,
    body        TEXT NOT NULL,
    gold        INTEGER NOT NULL DEFAULT 0,
    sent_at     INTEGER NOT NULL,
    read        INTEGER NOT NULL DEFAULT 0,
    returned    INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS mail_recipient ON mail(recipient);
CREATE TABLE IF NOT EXISTS mail_items (
    mail       INTEGER NOT NULL REFERENCES mail(id) ON DELETE CASCADE,
    seq        INTEGER NOT NULL,
    item       TEXT NOT NULL,
    variant    TEXT NOT NULL,
    count      INTEGER NOT NULL,
    gear_uid   INTEGER,
    gear       TEXT,
    parts      TEXT,
    affixes    TEXT,
    upgrade    INTEGER NOT NULL DEFAULT 0,
    durability INTEGER NOT NULL DEFAULT 100,
    PRIMARY KEY (mail, seq)
);
CREATE INDEX IF NOT EXISTS mail_items_gear_uid ON mail_items(gear_uid);
)SQL";

// Stage 12: companies and their members (docs/SOCIAL.md#companies). The server keeps names and
// tags unique (case-insensitive); an account belongs to one company at most.
constexpr const char* kSchemaV10 = R"SQL(
CREATE TABLE IF NOT EXISTS companies (
    id      INTEGER PRIMARY KEY,
    name    TEXT NOT NULL,
    tag     TEXT NOT NULL,
    founded INTEGER NOT NULL,
    motd    TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS company_members (
    account TEXT PRIMARY KEY,
    company INTEGER NOT NULL REFERENCES companies(id) ON DELETE CASCADE,
    name    TEXT NOT NULL,
    rank    INTEGER NOT NULL,
    joined  INTEGER NOT NULL,
    seq     INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS company_members_company ON company_members(company);
)SQL";

// Stage 12 milestone 10: the company vault (its slots, as in `inventory`), its log, and what each
// member took out today.
constexpr const char* kSchemaV13 = R"SQL(
CREATE TABLE IF NOT EXISTS company_bank (
    company    INTEGER NOT NULL REFERENCES companies(id) ON DELETE CASCADE,
    slot       INTEGER NOT NULL,
    item       TEXT NOT NULL,
    variant    TEXT NOT NULL,
    count      INTEGER NOT NULL,
    gear_uid   INTEGER,
    gear       TEXT,
    parts      TEXT,
    affixes    TEXT,
    upgrade    INTEGER NOT NULL DEFAULT 0,
    durability INTEGER NOT NULL DEFAULT 100,
    PRIMARY KEY (company, slot)
);
CREATE INDEX IF NOT EXISTS company_bank_gear_uid ON company_bank(gear_uid);
CREATE TABLE IF NOT EXISTS company_log (
    company INTEGER NOT NULL REFERENCES companies(id) ON DELETE CASCADE,
    seq     INTEGER NOT NULL,
    at      INTEGER NOT NULL,
    text    TEXT NOT NULL,
    PRIMARY KEY (company, seq)
);
)SQL";
// Stage 13: pawn shop resale shelves (ShelfRecord), keyed by the shop's place.
constexpr const char* kSchemaV14 = R"SQL(
CREATE TABLE IF NOT EXISTS vendor_resale (
    place      TEXT NOT NULL,
    seq        INTEGER NOT NULL,
    item       TEXT NOT NULL,
    variant    TEXT NOT NULL,
    count      INTEGER NOT NULL,
    gear_uid   INTEGER,
    gear       TEXT,
    parts      TEXT,
    affixes    TEXT,
    upgrade    INTEGER NOT NULL DEFAULT 0,
    durability INTEGER NOT NULL DEFAULT 100,
    price      INTEGER NOT NULL,
    on_from    INTEGER NOT NULL,
    on_until   INTEGER NOT NULL,
    PRIMARY KEY (place, seq)
);
CREATE INDEX IF NOT EXISTS vendor_resale_gear_uid ON vendor_resale(gear_uid);
)SQL";
// Stage 13: the player market (ListingRecord, SaleRecord).
constexpr const char* kSchemaV15 = R"SQL(
CREATE TABLE IF NOT EXISTS market_listings (
    id          INTEGER PRIMARY KEY,
    seller      TEXT NOT NULL,
    seller_name TEXT NOT NULL,
    channel     INTEGER NOT NULL DEFAULT 0,
    place       TEXT NOT NULL DEFAULT '',
    item        TEXT NOT NULL,
    variant     TEXT NOT NULL,
    count       INTEGER NOT NULL,
    gear_uid    INTEGER,
    gear        TEXT,
    parts       TEXT,
    affixes     TEXT,
    upgrade     INTEGER NOT NULL DEFAULT 0,
    durability  INTEGER NOT NULL DEFAULT 100,
    price       INTEGER NOT NULL,
    fee         INTEGER NOT NULL DEFAULT 0,
    listed      INTEGER NOT NULL,
    expires     INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS market_listings_seller ON market_listings(seller);
CREATE INDEX IF NOT EXISTS market_listings_gear_uid ON market_listings(gear_uid);
CREATE TABLE IF NOT EXISTS market_sales (
    id       INTEGER PRIMARY KEY AUTOINCREMENT,
    item_key TEXT NOT NULL,
    count    INTEGER NOT NULL,
    price    INTEGER NOT NULL,
    at       INTEGER NOT NULL,
    channel  INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS market_sales_key ON market_sales(item_key, id);
)SQL";
constexpr const char* kSchemaV16 = R"SQL(
CREATE TABLE IF NOT EXISTS bazaar_stalls (
    place       TEXT PRIMARY KEY,
    town        TEXT NOT NULL,
    number      INTEGER NOT NULL,
    renter      TEXT NOT NULL,
    renter_name TEXT NOT NULL,
    rented      INTEGER NOT NULL,
    paid_until  INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS bazaar_stalls_renter ON bazaar_stalls(renter);
)SQL";
constexpr const char* kSchemaV17 = R"SQL(
ALTER TABLE characters ADD COLUMN talents TEXT NOT NULL DEFAULT '';
)SQL";
// Stage 15: Heroic dungeon rewards taken, by UTC day (docs/DUNGEONS.md#heroic).
constexpr const char* kSchemaV18 = R"SQL(
CREATE TABLE IF NOT EXISTS heroic_lockouts (
    account TEXT NOT NULL,
    dungeon TEXT NOT NULL,
    day     INTEGER NOT NULL,
    PRIMARY KEY (account, dungeon)
);
)SQL";
constexpr const char* kSchemaV13Members = R"SQL(
ALTER TABLE company_members ADD COLUMN out_day INTEGER NOT NULL DEFAULT 0;
ALTER TABLE company_members ADD COLUMN gold_out INTEGER NOT NULL DEFAULT 0;
ALTER TABLE company_members ADD COLUMN items_out INTEGER NOT NULL DEFAULT 0;
)SQL";

// Stage 12 milestone 9: the company purse and its leased hall.
constexpr const char* kSchemaV12 = R"SQL(
ALTER TABLE companies ADD COLUMN gold INTEGER NOT NULL DEFAULT 0;
ALTER TABLE companies ADD COLUMN hall TEXT NOT NULL DEFAULT '';
ALTER TABLE companies ADD COLUMN hall_leased INTEGER NOT NULL DEFAULT 0;
ALTER TABLE companies ADD COLUMN hall_paid_until INTEGER NOT NULL DEFAULT 0;
)SQL";

// Stage 12 milestone 6: a note on each member.
constexpr const char* kSchemaV11 = R"SQL(
ALTER TABLE company_members ADD COLUMN note TEXT NOT NULL DEFAULT '';
)SQL";

constexpr const char* kSchemaV5 = R"SQL(
ALTER TABLE characters ADD COLUMN bank_tabs INTEGER NOT NULL DEFAULT 2;
ALTER TABLE inventory ADD COLUMN durability INTEGER NOT NULL DEFAULT 100;
)SQL";

constexpr const char* kSchemaV4 = R"SQL(
ALTER TABLE characters ADD COLUMN quests TEXT NOT NULL DEFAULT '';
)SQL";

constexpr const char* kSchemaV3 = R"SQL(
ALTER TABLE characters ADD COLUMN look TEXT NOT NULL DEFAULT '';
)SQL";

constexpr const char* kSchemaV2 = R"SQL(
CREATE TABLE IF NOT EXISTS parties (
    id     INTEGER PRIMARY KEY,
    leader TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS party_members (
    party   INTEGER NOT NULL REFERENCES parties(id) ON DELETE CASCADE,
    account TEXT NOT NULL,
    display TEXT NOT NULL,
    ord     INTEGER NOT NULL,
    PRIMARY KEY (party, account)
);
)SQL";

constexpr const char* kSchemaV1 = R"SQL(
CREATE TABLE IF NOT EXISTS accounts (
    name       TEXT PRIMARY KEY,
    display    TEXT NOT NULL,
    key_hash   TEXT NOT NULL DEFAULT '',
    salt       TEXT NOT NULL DEFAULT '',
    created    INTEGER NOT NULL DEFAULT 0,
    last_login INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS characters (
    account         TEXT PRIMARY KEY REFERENCES accounts(name) ON DELETE CASCADE,
    class           TEXT NOT NULL DEFAULT '',
    spec            TEXT NOT NULL DEFAULT '',
    level           INTEGER NOT NULL DEFAULT 1,
    xp              INTEGER NOT NULL DEFAULT 0,
    gold            INTEGER NOT NULL DEFAULT 0,
    has_pos         INTEGER NOT NULL DEFAULT 0,
    x REAL NOT NULL DEFAULT 0, y REAL NOT NULL DEFAULT 0, z REAL NOT NULL DEFAULT 0, yaw REAL NOT NULL DEFAULT 0,
    action_bar      TEXT NOT NULL DEFAULT '',
    inventory_saved INTEGER NOT NULL DEFAULT 0,
    saved_at        INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS inventory (
    account  TEXT NOT NULL REFERENCES characters(account) ON DELETE CASCADE,
    slot     INTEGER NOT NULL,
    item     TEXT NOT NULL DEFAULT '',
    variant  TEXT NOT NULL DEFAULT '',
    count    INTEGER NOT NULL DEFAULT 0,
    gear_uid INTEGER,
    gear     TEXT,
    parts    TEXT,
    affixes  TEXT,
    upgrade  INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account, slot)
);
CREATE INDEX IF NOT EXISTS inventory_gear_uid ON inventory(gear_uid);
CREATE TABLE IF NOT EXISTS world_timers (
    x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
    from_bits INTEGER NOT NULL, to_bits INTEGER NOT NULL, remaining REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS world_props (
    x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
    owner TEXT NOT NULL, item TEXT NOT NULL, replaced INTEGER NOT NULL,
    PRIMARY KEY (x, y, z)
);
CREATE TABLE IF NOT EXISTS meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
)SQL";

// v20 (Stage 15 milestone 11): achievements' progress and when they were done
// (docs/ACHIEVEMENTS.md), and the title a character wears.
constexpr const char* kSchemaV20 = R"SQL(
CREATE TABLE IF NOT EXISTS character_achievements (
    account     TEXT NOT NULL,
    achievement TEXT NOT NULL,
    progress    INTEGER NOT NULL DEFAULT 0,
    completed   INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (account, achievement)
);
)SQL";
constexpr const char* kSchemaV20Title = R"SQL(
ALTER TABLE characters ADD COLUMN title TEXT NOT NULL DEFAULT '';
)SQL";

// v19: Master Server player accounts and multi-character ownership (Milestone 3).
constexpr const char* kSchemaV19 = R"SQL(
CREATE TABLE IF NOT EXISTS player_accounts (
    player_id    TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    created      INTEGER NOT NULL,
    last_login   INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS accounts_owner_player ON accounts(owner_player_id);
)SQL";

// v21 (Stage 16 milestone 3): deleted characters of level 10 or more, kept 30 days.
constexpr const char* kSchemaV21 = R"SQL(
CREATE TABLE IF NOT EXISTS deleted_characters (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    name            TEXT NOT NULL,
    display         TEXT NOT NULL,
    owner_player_id TEXT NOT NULL,
    class           TEXT NOT NULL,
    level           INTEGER NOT NULL,
    deleted_at      INTEGER NOT NULL,
    purge_at        INTEGER NOT NULL,
    data            TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS deleted_characters_owner ON deleted_characters(owner_player_id);
)SQL";

// v22 (Stage 16 milestone 8): moderation (ModerationStore.h).
constexpr const char* kSchemaV22 = R"SQL(
CREATE TABLE IF NOT EXISTS roles (
    holder     TEXT PRIMARY KEY,
    role       TEXT NOT NULL,
    granted_by TEXT NOT NULL,
    granted_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS punishments (
    kind     TEXT NOT NULL,
    holder   TEXT NOT NULL,
    name     TEXT NOT NULL,
    address  TEXT NOT NULL,
    at       INTEGER NOT NULL,
    until    INTEGER NOT NULL,
    reason   TEXT NOT NULL,
    given_by TEXT NOT NULL,
    PRIMARY KEY (kind, holder)
);
CREATE TABLE IF NOT EXISTS last_addresses (
    holder  TEXT PRIMARY KEY,
    address TEXT NOT NULL,
    at      INTEGER NOT NULL
);
)SQL";

// v23 (Stage 16 milestone 9): the audit log (AuditStore.h).
constexpr const char* kSchemaV23 = R"SQL(
CREATE TABLE IF NOT EXISTS audit_log (
    id     INTEGER PRIMARY KEY AUTOINCREMENT,
    at     INTEGER NOT NULL,
    kind   TEXT NOT NULL,
    actor  TEXT NOT NULL,
    target TEXT NOT NULL,
    detail TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS audit_log_at ON audit_log(at);
CREATE INDEX IF NOT EXISTS audit_log_actor ON audit_log(actor);
CREATE INDEX IF NOT EXISTS audit_log_target ON audit_log(target);
)SQL";

// v24 (Stage 16 milestone 12): raids, and when rares and world bosses may next appear.
constexpr const char* kSchemaV24 = R"SQL(
CREATE TABLE IF NOT EXISTS raids (
    id     INTEGER PRIMARY KEY,
    leader TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS raid_parties (
    raid  INTEGER NOT NULL,
    party INTEGER NOT NULL,
    ord   INTEGER NOT NULL,
    PRIMARY KEY (raid, party)
);
CREATE TABLE IF NOT EXISTS raid_assistants (
    raid    INTEGER NOT NULL,
    account TEXT NOT NULL,
    PRIMARY KEY (raid, account)
);
CREATE TABLE IF NOT EXISTS creature_timers (
    creature TEXT PRIMARY KEY,
    at       REAL NOT NULL,
    place    INTEGER NOT NULL,
    up       INTEGER NOT NULL
);
)SQL";

// Added only when missing, so a re-run over a file that already has the column succeeds.
constexpr const char* kSchemaV19Owner = R"SQL(
ALTER TABLE accounts ADD COLUMN owner_player_id TEXT NOT NULL DEFAULT '';
)SQL";

i64 unixNow()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string partsToJson(const std::vector<GearPartInstance>& parts)
{
    nlohmann::json j = nlohmann::json::array();
    for (const auto& p : parts) j.push_back({p.slot, p.part, p.material});
    return j.dump();
}

std::vector<GearPartInstance> partsFromJson(const std::string& text)
{
    std::vector<GearPartInstance> out;
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& e : j)
        if (e.is_array() && e.size() == 3 && e[0].is_string() && e[1].is_string() && e[2].is_string())
            out.push_back({e[0].get<std::string>(), e[1].get<std::string>(), e[2].get<std::string>()});
    return out;
}

std::string affixesToJson(const std::vector<std::string>& a) { return nlohmann::json(a).dump(); }

std::vector<std::string> affixesFromJson(const std::string& text)
{
    std::vector<std::string> out;
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_array())
        for (const auto& e : j)
            if (e.is_string()) out.push_back(e.get<std::string>());
    return out;
}

// Slot contents in the shared item columns (item, variant, count, gear_uid, gear, parts, affixes,
// upgrade, durability), from parameter `first`. False for an empty slot.
bool bindSlot(Statement& s, int first, const SlotContent& c)
{
    if (const auto* st = std::get_if<ItemStack>(&c))
    {
        s.bind(first, st->item).bind(first + 1, st->variant).bind(first + 2, static_cast<i64>(st->count));
        s.bindNull(first + 3).bindNull(first + 4).bindNull(first + 5).bindNull(first + 6).bind(first + 7, i64{0}).bind(first + 8, static_cast<i64>(kMaxDurability));
        return true;
    }
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        s.bind(first, std::string_view()).bind(first + 1, std::string_view()).bind(first + 2, i64{1});
        s.bind(first + 3, static_cast<i64>(g->uid)).bind(first + 4, g->gear).bind(first + 5, partsToJson(g->parts));
        s.bind(first + 6, affixesToJson(g->affixes)).bind(first + 7, static_cast<i64>(g->upgrade)).bind(first + 8, static_cast<i64>(g->durability));
        return true;
    }
    return false;
}

// The same columns read back from column `first`; monostate for an empty stack.
SlotContent readSlot(const Statement& s, int first)
{
    if (!s.isNull(first + 4))
    {
        GearInstance g;
        g.uid = static_cast<u64>(s.getInt(first + 3));
        g.gear = s.getText(first + 4);
        g.parts = partsFromJson(s.getText(first + 5));
        g.affixes = affixesFromJson(s.getText(first + 6));
        g.upgrade = static_cast<i32>(s.getInt(first + 7));
        g.durability = static_cast<i32>(std::clamp<i64>(s.getInt(first + 8), 0, kMaxDurability));
        return g;
    }
    ItemStack st{s.getText(first), s.getText(first + 1), static_cast<u32>(std::clamp<i64>(s.getInt(first + 2), 0, 0xFFFFFFFFll))};
    if (st.count == 0) return std::monostate{};
    return st;
}

std::optional<std::string> readFile(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

bool migrate(Database& db)
{
    const int v = db.userVersion();
    if (v < 0) return false;
    if (v > kGameSchemaVersion)
    {
        BQ_LOG_ERROR("db", "game database schema v{} is newer than this server (v{})", v, kGameSchemaVersion);
        return false;
    }
    if (v == kGameSchemaVersion) return db.exec(kSkillsTable);
    Transaction t(db);
    if (!t.active()) return false;
    // v0 -> v1: the first schema. Later versions add steps here, one per version.
    if (v < 1 && !db.exec(kSchemaV1)) return false;
    if (v < 2 && !db.exec(kSchemaV2)) return false; // Stage 6B: parties
    if (v < 3 && !db.exec(kSchemaV3)) return false; // layered player look
    if (v < 4 && !db.exec(kSchemaV4)) return false; // quest log
    if (v < 5 && !db.exec(kSchemaV5)) return false; // bank tabs (bank items share the inventory table)
    if (v < 6 && !db.exec(kSchemaV6)) return false; // Stage 10: bind point, recall, exploration
    if (!db.exec(kSkillsTable)) return false;       // ... and skills and learned recipes (v6)
    if (v < 7 && !db.exec(kSchemaV7)) return false; // Stage 11: reputation
    if (v < 8 && !db.exec(kSchemaV8)) return false; // Stage 12: friends and ignores
    if (v < 9 && !db.exec(kSchemaV9)) return false; // Stage 12: mail
    if (v < 10 && !db.exec(kSchemaV10)) return false; // Stage 12: companies
    if (v < 11) // Stage 12: member notes (only if missing: a file stepped back by hand may have it)
    {
        bool hasNote = false;
        auto cols = db.prepare("PRAGMA table_info(company_members);");
        while (cols.step())
            if (cols.getText(1) == "note") hasNote = true;
        if (!hasNote && !db.exec(kSchemaV11)) return false;
    }
    if (v < 12) // Stage 12: the company purse and hall (only if missing, as for v11)
    {
        bool hasGold = false;
        auto cols = db.prepare("PRAGMA table_info(companies);");
        while (cols.step())
            if (cols.getText(1) == "gold") hasGold = true;
        if (!hasGold && !db.exec(kSchemaV12)) return false;
    }
    if (v < 13) // Stage 12: the company vault and log; withdrawal counts (columns only if missing)
    {
        if (!db.exec(kSchemaV13)) return false;
        bool hasOut = false;
        auto cols = db.prepare("PRAGMA table_info(company_members);");
        while (cols.step())
            if (cols.getText(1) == "out_day") hasOut = true;
        if (!hasOut && !db.exec(kSchemaV13Members)) return false;
    }
    if (v < 14 && !db.exec(kSchemaV14)) return false; // Stage 13: pawn shop resale shelves
    if (v < 15 && !db.exec(kSchemaV15)) return false; // Stage 13: the player market
    if (v < 16 && !db.exec(kSchemaV16)) return false; // Stage 13: Bazaar stalls
    if (v < 17) // Stage 14: talents (the column only if missing, as for v11)
    {
        bool has = false;
        auto cols = db.prepare("PRAGMA table_info(characters);");
        while (cols.step())
            if (cols.getText(1) == "talents") has = true;
        if (!has && !db.exec(kSchemaV17)) return false;
    }
    if (v < 18 && !db.exec(kSchemaV18)) return false; // Stage 15: Heroic lockouts
    if (v < 19) // Milestone 3: Master Server player_accounts & multi-character slots
    {
        bool has = false;
        auto cols = db.prepare("PRAGMA table_info(accounts);");
        while (cols.step())
            if (cols.getText(1) == "owner_player_id") has = true;
        if (!has && !db.exec(kSchemaV19Owner)) return false;
        if (!db.exec(kSchemaV19)) return false;
    }
    if (v < 20) // Stage 15 milestone 11: achievements and titles
    {
        bool has = false;
        auto cols = db.prepare("PRAGMA table_info(characters);");
        while (cols.step())
            if (cols.getText(1) == "title") has = true;
        if (!has && !db.exec(kSchemaV20Title)) return false;
        if (!db.exec(kSchemaV20)) return false;
    }
    if (v < 21 && !db.exec(kSchemaV21)) return false; // Stage 16: deleted characters
    if (v < 22 && !db.exec(kSchemaV22)) return false; // Stage 16: moderation
    if (v < 23 && !db.exec(kSchemaV23)) return false; // Stage 16: the audit log
    if (v < 24 && !db.exec(kSchemaV24)) return false; // Stage 16: raids and creature timers
    if (!db.setUserVersion(kGameSchemaVersion)) return false;
    if (!t.commit()) return false;
    BQ_LOG_INFO("db", "game database schema v{} -> v{}", v, kGameSchemaVersion);
    return true;
}

std::vector<AccountRecord> loadAccounts(Database& db)
{
    std::vector<AccountRecord> out;
    auto s = db.prepare("SELECT name, display, key_hash, salt, created, last_login, owner_player_id FROM accounts;");
    while (s.step())
        out.push_back({s.getText(0), s.getText(1), s.getText(2), s.getText(3), s.getInt(4), s.getInt(5), s.getText(6)});
    return out;
}

bool upsertAccount(Database& db, const AccountRecord& a)
{
    auto s = db.prepare(
        "INSERT INTO accounts (name, display, key_hash, salt, created, last_login, owner_player_id) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
        "ON CONFLICT(name) DO UPDATE SET display = ?2, key_hash = ?3, salt = ?4, last_login = ?6, owner_player_id = ?7;");
    s.bind(1, a.key).bind(2, a.display).bind(3, a.keyHash).bind(4, a.salt);
    s.bind(5, a.created ? a.created : unixNow()).bind(6, a.lastLogin).bind(7, a.ownerPlayerId);
    return s.run();
}

bool touchLogin(Database& db, std::string_view key, i64 when)
{
    auto s = db.prepare("UPDATE accounts SET last_login = ?2 WHERE name = ?1;");
    s.bind(1, key).bind(2, when);
    return s.run();
}

bool upsertPlayerAccount(Database& db, std::string_view playerId, std::string_view displayName, i64 when)
{
    if (playerId.empty()) return false;
    const i64 ts = when ? when : unixNow();
    auto s = db.prepare(
        "INSERT INTO player_accounts (player_id, display_name, created, last_login) VALUES (?1, ?2, ?3, ?3) "
        "ON CONFLICT(player_id) DO UPDATE SET display_name = ?2, last_login = ?3;");
    s.bind(1, playerId).bind(2, displayName).bind(3, ts);
    return s.run();
}

int countCharactersForPlayer(Database& db, std::string_view playerId)
{
    if (playerId.empty()) return 0;
    auto s = db.prepare("SELECT COUNT(*) FROM accounts WHERE owner_player_id = ?1;");
    s.bind(1, playerId);
    return s.step() ? static_cast<int>(s.getInt(0)) : 0;
}

std::vector<CharacterSlotSummary> listCharactersForPlayer(Database& db, std::string_view playerId)
{
    std::vector<CharacterSlotSummary> out;
    if (playerId.empty()) return out;
    auto s = db.prepare(
        "SELECT a.name, a.display, COALESCE(c.class, ''), COALESCE(c.level, 1) "
        "FROM accounts a LEFT JOIN characters c ON c.account = a.name "
        "WHERE a.owner_player_id = ?1 ORDER BY a.created ASC, a.name ASC;");
    s.bind(1, playerId);
    while (s.step())
    {
        CharacterSlotSummary sum;
        sum.key = s.getText(0);
        sum.name = s.getText(1);
        sum.cls = s.getText(2);
        sum.level = static_cast<int>(std::max<i64>(1, s.getInt(3)));
        out.push_back(std::move(sum));
    }
    return out;
}

bool createCharacterForPlayer(Database& db, std::string_view playerId, std::string_view displayName, int maxCharacters, std::string* err)
{
    auto fail = [&](std::string msg)
    {
        if (err) *err = std::move(msg);
        return false;
    };
    if (playerId.empty()) return fail("Missing player account");
    if (maxCharacters < 1) maxCharacters = 1;

    std::string trimmed(displayName);
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
    if (trimmed.size() < 2 || trimmed.size() > 32) return fail("Character name must be 2 to 32 characters");
    for (unsigned char c : trimmed)
        if (!std::isalnum(c) && c != '_' && c != '-' && c != ' ') return fail("Character name contains invalid characters");

    const std::string key = foldName(trimmed);
    Transaction t(db);
    if (!t.active()) return fail("Database transaction failed");

    // Ensure the owning player_accounts row exists.
    const i64 ts = unixNow();
    {
        auto p = db.prepare(
            "INSERT INTO player_accounts (player_id, display_name, created, last_login) VALUES (?1, ?2, ?3, ?3) "
            "ON CONFLICT(player_id) DO NOTHING;");
        p.bind(1, playerId).bind(2, trimmed).bind(3, ts);
        if (!p.run()) return fail("Failed to ensure player account");
    }

    // Enforce character slot limit.
    {
        auto cnt = db.prepare("SELECT COUNT(*) FROM accounts WHERE owner_player_id = ?1;");
        cnt.bind(1, playerId);
        const int current = cnt.step() ? static_cast<int>(cnt.getInt(0)) : 0;
        if (current >= maxCharacters) return fail("Character limit reached (" + std::to_string(current) + "/" + std::to_string(maxCharacters) + ")");
    }

    // Reject duplicate character names (case-insensitive).
    {
        auto dup = db.prepare("SELECT 1 FROM accounts WHERE name = ?1;");
        dup.bind(1, key);
        if (dup.step()) return fail("That character name is already taken");
    }

    // Create the character's account + initial character row.
    {
        auto insA = db.prepare(
            "INSERT INTO accounts (name, display, key_hash, salt, created, last_login, owner_player_id) "
            "VALUES (?1, ?2, '', '', ?3, 0, ?4);");
        insA.bind(1, key).bind(2, trimmed).bind(3, ts).bind(4, playerId);
        if (!insA.run()) return fail("Failed to create character account");
    }
    {
        auto insC = db.prepare(
            "INSERT INTO characters (account, class, spec, level, xp, gold, inventory_saved, saved_at) "
            "VALUES (?1, '', '', 1, 0, 0, 0, ?2);");
        insC.bind(1, key).bind(2, ts);
        if (!insC.run()) return fail("Failed to create character row");
    }

    if (!t.commit()) return fail("Failed to commit new character");
    return true;
}

bool deleteCharacterForPlayer(Database& db, std::string_view playerId, std::string_view characterKey, std::string* err)
{
    auto fail = [&](std::string msg)
    {
        if (err) *err = std::move(msg);
        return false;
    };
    if (playerId.empty() || characterKey.empty()) return fail("Invalid character");

    const std::string key = foldName(characterKey);
    Transaction t(db);
    if (!t.active()) return fail("Database transaction failed");

    auto check = db.prepare("SELECT owner_player_id FROM accounts WHERE name = ?1;");
    check.bind(1, key);
    if (!check.step()) return fail("Character not found");
    if (check.getText(0) != playerId) return fail("Character does not belong to this account");

    auto cleanup = [&](const char* sql)
    {
        auto s = db.prepare(sql);
        s.bind(1, key);
        return s.run();
    };
    if (!cleanup("DELETE FROM character_skills WHERE account = ?1;")) return fail("Failed to delete skills");
    if (!cleanup("DELETE FROM character_recipes WHERE account = ?1;")) return fail("Failed to delete recipes");
    if (!cleanup("DELETE FROM character_reputation WHERE account = ?1;")) return fail("Failed to delete reputation");
    if (!cleanup("DELETE FROM friends WHERE account = ?1 OR friend = ?1;")) return fail("Failed to delete friends");
    if (!cleanup("DELETE FROM ignores WHERE account = ?1 OR ignored = ?1;")) return fail("Failed to delete ignores");
    if (!cleanup("DELETE FROM heroic_lockouts WHERE account = ?1;")) return fail("Failed to delete lockouts");
    if (!cleanup("DELETE FROM mail WHERE recipient = ?1;")) return fail("Failed to delete mail");
    if (!cleanup("DELETE FROM party_members WHERE account = ?1;")) return fail("Failed to delete party membership");
    if (!cleanup("DELETE FROM character_achievements WHERE account = ?1;")) return fail("Failed to delete achievements");
    if (!cleanup("DELETE FROM accounts WHERE name = ?1;")) return fail("Failed to delete character");

    if (!t.commit()) return fail("Failed to commit character deletion");
    return true;
}

namespace
{
// A character's own rows, parents first so foreign keys hold when they're put back.
struct OwnTable
{
    const char* table;
    const char* keyColumn;
};
constexpr OwnTable kOwnTables[] = {
    {"accounts", "name"},
    {"characters", "account"},
    {"inventory", "account"},
    {"character_skills", "account"},
    {"character_recipes", "account"},
    {"character_reputation", "account"},
    {"character_achievements", "account"},
    {"heroic_lockouts", "account"},
};

nlohmann::json rowsOf(Database& db, const OwnTable& t, std::string_view key)
{
    nlohmann::json rows = nlohmann::json::array();
    auto s = db.prepare(std::format("SELECT * FROM {} WHERE {} = ?1;", t.table, t.keyColumn));
    s.bind(1, key);
    while (s.step())
    {
        nlohmann::json row = nlohmann::json::object();
        for (int c = 0; c < s.columnCount(); ++c)
        {
            const std::string col = s.columnName(c);
            switch (s.columnType(c))
            {
                case Statement::ColumnType::Integer: row[col] = s.getInt(c); break;
                case Statement::ColumnType::Real: row[col] = s.getDouble(c); break;
                case Statement::ColumnType::Text: row[col] = s.getText(c); break;
                case Statement::ColumnType::Blob: row[col] = nlohmann::json{{"blob", toHex(s.getBlob(c))}}; break;
                case Statement::ColumnType::Null: row[col] = nullptr; break;
            }
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<u8> fromHexBytes(const std::string& hex)
{
    std::vector<u8> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<u8>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return out;
}
} // namespace

bool archiveCharacter(Database& db, std::string_view characterKey, i64 purgeAt, std::string* err)
{
    auto fail = [&](std::string msg)
    {
        if (err) *err = std::move(msg);
        return false;
    };
    const std::string key = foldName(characterKey);
    auto acc = db.prepare("SELECT display, owner_player_id FROM accounts WHERE name = ?1;");
    acc.bind(1, key);
    if (!acc.step()) return fail("Character not found");
    const std::string display = acc.getText(0), owner = acc.getText(1);
    std::string cls;
    i64 level = 1;
    {
        auto c = db.prepare("SELECT class, level FROM characters WHERE account = ?1;");
        c.bind(1, key);
        if (c.step())
        {
            cls = c.getText(0);
            level = c.getInt(1);
        }
    }
    nlohmann::json data = nlohmann::json::object();
    for (const auto& t : kOwnTables) data[t.table] = rowsOf(db, t, key);
    auto ins = db.prepare("INSERT INTO deleted_characters (name, display, owner_player_id, class, level, deleted_at, purge_at, data) "
                          "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);");
    ins.bind(1, key).bind(2, display).bind(3, owner).bind(4, cls).bind(5, level).bind(6, unixNow()).bind(7, purgeAt).bind(8, data.dump());
    if (!ins.run()) return fail("Failed to keep the deleted character");
    return true;
}

std::vector<DeletedCharacter> listDeletedCharacters(Database& db, std::string_view ownerPlayerId)
{
    std::vector<DeletedCharacter> out;
    auto s = db.prepare(ownerPlayerId.empty() ? "SELECT id, name, display, owner_player_id, class, level, deleted_at, purge_at FROM deleted_characters ORDER BY id;" : "SELECT id, name, display, owner_player_id, class, level, deleted_at, purge_at FROM deleted_characters WHERE owner_player_id = ?1 ORDER BY id;");
    if (!ownerPlayerId.empty()) s.bind(1, ownerPlayerId);
    while (s.step())
        out.push_back({s.getInt(0), s.getText(1), s.getText(2), s.getText(3), s.getText(4), static_cast<int>(s.getInt(5)), s.getInt(6), s.getInt(7)});
    return out;
}

bool restoreDeletedCharacter(Database& db, i64 id, std::string* err)
{
    auto fail = [&](std::string msg)
    {
        if (err) *err = std::move(msg);
        return false;
    };
    auto get = db.prepare("SELECT name, data FROM deleted_characters WHERE id = ?1;");
    get.bind(1, id);
    if (!get.step()) return fail("No such deleted character");
    const std::string key = get.getText(0);
    const auto data = nlohmann::json::parse(get.getText(1), nullptr, false);
    if (!data.is_object()) return fail("The kept copy is damaged");
    {
        auto taken = db.prepare("SELECT 1 FROM accounts WHERE name = ?1;");
        taken.bind(1, key);
        if (taken.step()) return fail("The name is in use again");
    }
    Transaction t(db);
    if (!t.active()) return fail("Database transaction failed");
    for (const auto& own : kOwnTables)
    {
        const auto rows = data.value(own.table, nlohmann::json::array());
        for (const auto& row : rows)
        {
            if (!row.is_object() || row.empty()) continue;
            std::string cols, marks;
            int n = 0;
            for (const auto& [col, _] : row.items())
            {
                cols += (n ? ", " : "") + col;
                marks += std::format("{}?{}", n ? ", " : "", n + 1);
                ++n;
            }
            auto ins = db.prepare(std::format("INSERT INTO {} ({}) VALUES ({});", own.table, cols, marks));
            int i = 1;
            for (const auto& [col, v] : row.items())
            {
                if (v.is_null()) ins.bindNull(i);
                else if (v.is_number_integer()) ins.bind(i, v.get<i64>());
                else if (v.is_number()) ins.bind(i, v.get<double>());
                else if (v.is_string()) ins.bind(i, std::string_view(v.get_ref<const std::string&>()));
                else if (v.is_object() && v.contains("blob"))
                {
                    const auto bytes = fromHexBytes(v.value("blob", ""));
                    ins.bind(i, std::span<const u8>(bytes));
                }
                else ins.bindNull(i);
                ++i;
            }
            if (!ins.run()) return fail(std::format("Failed to restore {}", own.table));
        }
    }
    auto del = db.prepare("DELETE FROM deleted_characters WHERE id = ?1;");
    del.bind(1, id);
    if (!del.run() || !t.commit()) return fail("Failed to commit the restore");
    return true;
}

int purgeDeletedCharacters(Database& db, i64 now)
{
    int n = 0;
    {
        auto c = db.prepare("SELECT COUNT(*) FROM deleted_characters WHERE purge_at <= ?1;");
        c.bind(1, now);
        if (c.step()) n = static_cast<int>(c.getInt(0));
    }
    if (n == 0) return 0;
    auto s = db.prepare("DELETE FROM deleted_characters WHERE purge_at <= ?1;");
    s.bind(1, now);
    return s.run() ? n : 0;
}

std::optional<CharacterRecord> loadCharacter(Database& db, std::string_view accountKey)
{
    auto s = db.prepare(
        "SELECT class, spec, level, xp, gold, has_pos, x, y, z, yaw, action_bar, inventory_saved, look, quests, bank_tabs, "
        "has_bind, bind_x, bind_y, bind_z, bind_name, recall_ready_at, explored, towns_visited, talents, title FROM characters WHERE account = ?1;");
    s.bind(1, accountKey);
    if (!s.step()) return std::nullopt;
    CharacterRecord c;
    c.cls = s.getText(0);
    c.spec = s.getText(1);
    c.level = static_cast<int>(s.getInt(2));
    c.xp = static_cast<u32>(std::max<i64>(0, s.getInt(3)));
    c.gold = static_cast<u64>(std::max<i64>(0, s.getInt(4)));
    c.hasPosition = s.getInt(5) != 0;
    c.x = static_cast<float>(s.getDouble(6));
    c.y = static_cast<float>(s.getDouble(7));
    c.z = static_cast<float>(s.getDouble(8));
    c.yaw = static_cast<float>(s.getDouble(9));
    c.actionBar = s.getText(10);
    c.inventorySaved = s.getInt(11) != 0;
    c.lookJson = s.getText(12);
    c.questsJson = s.getText(13);
    c.bankTabs = static_cast<int>(std::clamp<i64>(s.getInt(14), kBankStartTabs, kBankMaxTabs));
    c.hasBind = s.getInt(15) != 0;
    c.bindX = static_cast<float>(s.getDouble(16));
    c.bindY = static_cast<float>(s.getDouble(17));
    c.bindZ = static_cast<float>(s.getDouble(18));
    c.bindName = s.getText(19);
    c.recallReadyAt = s.getInt(20);
    c.explored = s.getBlob(21);
    c.townsVisited = s.getText(22);
    c.talentsJson = s.getText(23);
    c.title = s.getText(24);

    auto inv = db.prepare(
        "SELECT slot, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability FROM inventory WHERE account = ?1 ORDER BY slot;");
    inv.bind(1, accountKey);
    while (inv.step())
    {
        const int ref = static_cast<int>(inv.getInt(0));
        if (!inv.isNull(5))
        {
            GearInstance g;
            g.uid = static_cast<u64>(inv.getInt(4));
            g.gear = inv.getText(5);
            g.parts = partsFromJson(inv.getText(6));
            g.affixes = affixesFromJson(inv.getText(7));
            g.upgrade = static_cast<i32>(inv.getInt(8));
            g.durability = static_cast<i32>(std::clamp<i64>(inv.getInt(9), 0, kMaxDurability));
            c.inventory.emplace_back(ref, std::move(g));
        }
        else
        {
            ItemStack st{inv.getText(1), inv.getText(2), static_cast<u32>(std::max<i64>(0, inv.getInt(3)))};
            if (st.count > 0) c.inventory.emplace_back(ref, std::move(st));
        }
    }
    auto sk = db.prepare("SELECT skill, xp FROM character_skills WHERE account = ?1 ORDER BY skill;");
    sk.bind(1, accountKey);
    while (sk.step())
        if (const i64 xp = sk.getInt(1); xp > 0) c.skills.emplace_back(sk.getText(0), static_cast<u64>(xp));
    auto rc = db.prepare("SELECT recipe FROM character_recipes WHERE account = ?1 ORDER BY recipe;");
    rc.bind(1, accountKey);
    while (rc.step()) c.recipes.push_back(rc.getText(0));
    auto rp = db.prepare("SELECT faction, standing FROM character_reputation WHERE account = ?1 ORDER BY faction;");
    rp.bind(1, accountKey);
    while (rp.step())
        if (const i64 st = rp.getInt(1); st != 0) c.reputation.emplace_back(rp.getText(0), static_cast<i32>(std::clamp<i64>(st, -1000000, 1000000)));
    auto fr = db.prepare("SELECT friend FROM friends WHERE account = ?1 ORDER BY seq;");
    fr.bind(1, accountKey);
    while (fr.step()) c.friends.push_back(fr.getText(0));
    auto ig = db.prepare("SELECT ignored FROM ignores WHERE account = ?1 ORDER BY seq;");
    ig.bind(1, accountKey);
    while (ig.step()) c.ignores.push_back(ig.getText(0));
    auto hl = db.prepare("SELECT dungeon, day FROM heroic_lockouts WHERE account = ?1 ORDER BY dungeon;");
    hl.bind(1, accountKey);
    while (hl.step()) c.heroicLockouts.emplace_back(hl.getText(0), hl.getInt(1));
    auto ac = db.prepare("SELECT achievement, progress, completed FROM character_achievements WHERE account = ?1 ORDER BY achievement;");
    ac.bind(1, accountKey);
    while (ac.step())
        c.achievements.push_back({ac.getText(0), static_cast<u32>(std::clamp<i64>(ac.getInt(1), 0, 0xFFFFFFFFll)), std::max<i64>(0, ac.getInt(2))});
    return c;
}

bool saveCharacters(Database& db, std::span<const SaveRow> rows, std::span<const MailOp> mail, std::span<const CompanyOp> companies,
    std::span<const ShelfRecord> shelves, const MarketChanges& market)
{
    if (rows.empty() && mail.empty() && companies.empty() && shelves.empty() && market.empty()) return true;
    Transaction t(db);
    if (!t.active()) return false;
    auto up = db.prepare(
        "INSERT INTO characters (account, class, spec, level, xp, gold, has_pos, x, y, z, yaw, action_bar, "
        "inventory_saved, saved_at, look, quests, bank_tabs, has_bind, bind_x, bind_y, bind_z, bind_name, recall_ready_at, explored, towns_visited, talents, title) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23, ?24, ?25, ?26, ?27) "
        "ON CONFLICT(account) DO UPDATE SET class = ?2, spec = ?3, level = ?4, xp = ?5, gold = ?6, has_pos = ?7, x = ?8, "
        "y = ?9, z = ?10, yaw = ?11, action_bar = ?12, inventory_saved = ?13, saved_at = ?14, look = ?15, quests = ?16, bank_tabs = ?17, "
        "has_bind = ?18, bind_x = ?19, bind_y = ?20, bind_z = ?21, bind_name = ?22, recall_ready_at = ?23, explored = ?24, towns_visited = ?25, talents = ?26, title = ?27;");
    auto clear = db.prepare("DELETE FROM inventory WHERE account = ?1;");
    auto clearSkills = db.prepare("DELETE FROM character_skills WHERE account = ?1;");
    auto addSkill = db.prepare("INSERT INTO character_skills (account, skill, xp) VALUES (?1, ?2, ?3);");
    auto clearRecipes = db.prepare("DELETE FROM character_recipes WHERE account = ?1;");
    auto addRecipe = db.prepare("INSERT OR IGNORE INTO character_recipes (account, recipe) VALUES (?1, ?2);");
    auto clearRep = db.prepare("DELETE FROM character_reputation WHERE account = ?1;");
    auto addRep = db.prepare("INSERT OR REPLACE INTO character_reputation (account, faction, standing) VALUES (?1, ?2, ?3);");
    auto clearFriends = db.prepare("DELETE FROM friends WHERE account = ?1;");
    auto addFriend = db.prepare("INSERT OR IGNORE INTO friends (account, friend, seq) VALUES (?1, ?2, ?3);");
    auto clearHeroic = db.prepare("DELETE FROM heroic_lockouts WHERE account = ?1;");
    auto addHeroic = db.prepare("INSERT OR REPLACE INTO heroic_lockouts (account, dungeon, day) VALUES (?1, ?2, ?3);");
    auto clearIgnores = db.prepare("DELETE FROM ignores WHERE account = ?1;");
    auto clearAch = db.prepare("DELETE FROM character_achievements WHERE account = ?1;");
    auto addAch = db.prepare("INSERT OR REPLACE INTO character_achievements (account, achievement, progress, completed) VALUES (?1, ?2, ?3, ?4);");
    auto addIgnore = db.prepare("INSERT OR IGNORE INTO ignores (account, ignored, seq) VALUES (?1, ?2, ?3);");
    auto add = db.prepare(
        "INSERT INTO inventory (account, slot, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);");
    const i64 now = unixNow();
    for (const SaveRow& row : rows)
    {
        const std::string& key = row.account;
        const CharacterRecord& c = row.character;
        up.reset();
        up.bind(1, key).bind(2, c.cls).bind(3, c.spec).bind(4, static_cast<i64>(c.level)).bind(5, static_cast<i64>(c.xp));
        up.bind(6, static_cast<i64>(c.gold)).bind(7, static_cast<i64>(c.hasPosition ? 1 : 0));
        up.bind(8, static_cast<double>(c.x)).bind(9, static_cast<double>(c.y)).bind(10, static_cast<double>(c.z));
        up.bind(11, static_cast<double>(c.yaw)).bind(12, c.actionBar).bind(13, static_cast<i64>(c.inventorySaved ? 1 : 0)).bind(14, now).bind(15, c.lookJson).bind(16, c.questsJson);
        up.bind(17, static_cast<i64>(c.bankTabs));
        up.bind(18, static_cast<i64>(c.hasBind ? 1 : 0)).bind(19, static_cast<double>(c.bindX)).bind(20, static_cast<double>(c.bindY));
        up.bind(21, static_cast<double>(c.bindZ)).bind(22, c.bindName).bind(23, c.recallReadyAt);
        up.bind(24, std::span<const u8>(c.explored)).bind(25, c.townsVisited).bind(26, c.talentsJson).bind(27, c.title);
        if (!up.run()) return false;
        clearSkills.reset();
        clearSkills.bind(1, key);
        if (!clearSkills.run()) return false;
        for (const auto& [skill, xp] : c.skills)
        {
            if (xp == 0) continue;
            addSkill.reset();
            addSkill.bind(1, key).bind(2, skill).bind(3, static_cast<i64>(std::min<u64>(xp, 0x7FFFFFFFFFFFFFFFull)));
            if (!addSkill.run()) return false;
        }
        clearRecipes.reset();
        clearRecipes.bind(1, key);
        if (!clearRecipes.run()) return false;
        for (const auto& recipe : c.recipes)
        {
            addRecipe.reset();
            addRecipe.bind(1, key).bind(2, recipe);
            if (!addRecipe.run()) return false;
        }
        clearRep.reset();
        clearRep.bind(1, key);
        if (!clearRep.run()) return false;
        for (const auto& [faction, standing] : c.reputation)
        {
            if (standing == 0) continue;
            addRep.reset();
            addRep.bind(1, key).bind(2, faction).bind(3, static_cast<i64>(standing));
            if (!addRep.run()) return false;
        }
        clearFriends.reset();
        clearFriends.bind(1, key);
        if (!clearFriends.run()) return false;
        for (size_t i = 0; i < c.friends.size(); ++i)
        {
            addFriend.reset();
            addFriend.bind(1, key).bind(2, c.friends[i]).bind(3, static_cast<i64>(i));
            if (!addFriend.run()) return false;
        }
        clearIgnores.reset();
        clearIgnores.bind(1, key);
        if (!clearIgnores.run()) return false;
        for (size_t i = 0; i < c.ignores.size(); ++i)
        {
            addIgnore.reset();
            addIgnore.bind(1, key).bind(2, c.ignores[i]).bind(3, static_cast<i64>(i));
            if (!addIgnore.run()) return false;
        }
        clearHeroic.reset();
        clearHeroic.bind(1, key);
        if (!clearHeroic.run()) return false;
        for (const auto& [dungeon, day] : c.heroicLockouts)
        {
            addHeroic.reset();
            addHeroic.bind(1, key).bind(2, dungeon).bind(3, day);
            if (!addHeroic.run()) return false;
        }
        clearAch.reset();
        clearAch.bind(1, key);
        if (!clearAch.run()) return false;
        for (const auto& a : c.achievements)
        {
            addAch.reset();
            addAch.bind(1, key).bind(2, a.id).bind(3, static_cast<i64>(a.progress)).bind(4, a.completed);
            if (!addAch.run()) return false;
        }
        if (!c.inventorySaved || !row.writeInventory) continue;
        clear.reset();
        clear.bind(1, key);
        if (!clear.run()) return false;
        for (const auto& [ref, content] : c.inventory)
        {
            add.reset();
            add.bind(1, key).bind(2, static_cast<i64>(ref));
            if (const auto* st = std::get_if<ItemStack>(&content))
            {
                add.bind(3, st->item).bind(4, st->variant).bind(5, static_cast<i64>(st->count));
                add.bindNull(6).bindNull(7).bindNull(8).bindNull(9).bind(10, i64{0}).bind(11, static_cast<i64>(kMaxDurability));
            }
            else if (const auto* g = std::get_if<GearInstance>(&content))
            {
                add.bind(3, std::string_view()).bind(4, std::string_view()).bind(5, i64{1});
                add.bind(6, static_cast<i64>(g->uid)).bind(7, g->gear).bind(8, partsToJson(g->parts));
                add.bind(9, affixesToJson(g->affixes)).bind(10, static_cast<i64>(g->upgrade)).bind(11, static_cast<i64>(g->durability));
            }
            else
            {
                continue;
            }
            if (!add.run()) return false;
        }
    }
    if (!mail.empty())
    {
        auto delItems = db.prepare("DELETE FROM mail_items WHERE mail = ?1;");
        auto delMail = db.prepare("DELETE FROM mail WHERE id = ?1;");
        auto putMail = db.prepare(
            "INSERT OR REPLACE INTO mail (id, recipient, sender, sender_name, subject, body, gold, sent_at, read, returned) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);");
        auto putItem = db.prepare(
            "INSERT INTO mail_items (mail, seq, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);");
        for (const MailOp& op : mail)
        {
            const MailRecord& m = op.rec;
            delItems.reset();
            delItems.bind(1, m.id);
            if (!delItems.run()) return false;
            if (op.erase)
            {
                delMail.reset();
                delMail.bind(1, m.id);
                if (!delMail.run()) return false;
                continue;
            }
            putMail.reset();
            putMail.bind(1, m.id).bind(2, m.to).bind(3, m.from).bind(4, m.fromName).bind(5, m.subject).bind(6, m.body);
            putMail.bind(7, static_cast<i64>(m.gold)).bind(8, m.sentAt).bind(9, static_cast<i64>(m.read ? 1 : 0)).bind(10, static_cast<i64>(m.returned ? 1 : 0));
            if (!putMail.run()) return false;
            for (size_t i = 0; i < m.items.size(); ++i)
            {
                putItem.reset();
                putItem.bind(1, m.id).bind(2, static_cast<i64>(i));
                if (const auto* st = std::get_if<ItemStack>(&m.items[i]))
                {
                    putItem.bind(3, st->item).bind(4, st->variant).bind(5, static_cast<i64>(st->count));
                    putItem.bindNull(6).bindNull(7).bindNull(8).bindNull(9).bind(10, i64{0}).bind(11, static_cast<i64>(kMaxDurability));
                }
                else if (const auto* g = std::get_if<GearInstance>(&m.items[i]))
                {
                    putItem.bind(3, std::string_view()).bind(4, std::string_view()).bind(5, i64{1});
                    putItem.bind(6, static_cast<i64>(g->uid)).bind(7, g->gear).bind(8, partsToJson(g->parts));
                    putItem.bind(9, affixesToJson(g->affixes)).bind(10, static_cast<i64>(g->upgrade)).bind(11, static_cast<i64>(g->durability));
                }
                else continue;
                if (!putItem.run()) return false;
            }
        }
    }
    if (!companies.empty())
    {
        auto delMembers = db.prepare("DELETE FROM company_members WHERE company = ?1;");
        auto delBank = db.prepare("DELETE FROM company_bank WHERE company = ?1;");
        auto delLog = db.prepare("DELETE FROM company_log WHERE company = ?1;");
        auto putSlot = db.prepare(
            "INSERT INTO company_bank (company, slot, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);");
        auto putLog = db.prepare("INSERT INTO company_log (company, seq, at, text) VALUES (?1, ?2, ?3, ?4);");
        auto delCompany = db.prepare("DELETE FROM companies WHERE id = ?1;");
        auto putCompany = db.prepare("INSERT INTO companies (id, name, tag, founded, motd, gold, hall, hall_leased, hall_paid_until) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "
                                     "ON CONFLICT(id) DO UPDATE SET name = ?2, tag = ?3, founded = ?4, motd = ?5, gold = ?6, hall = ?7, hall_leased = ?8, hall_paid_until = ?9;");
        auto putMember = db.prepare("INSERT OR REPLACE INTO company_members (account, company, name, rank, joined, seq, note, out_day, gold_out, items_out) "
                                    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);");
        for (const CompanyOp& op : companies)
        {
            const CompanyRecord& c = op.rec;
            delMembers.reset();
            delMembers.bind(1, c.id);
            if (!delMembers.run()) return false;
            for (auto* del : {&delBank, &delLog})
            {
                del->reset();
                del->bind(1, c.id);
                if (!del->run()) return false;
            }
            if (op.erase)
            {
                delCompany.reset();
                delCompany.bind(1, c.id);
                if (!delCompany.run()) return false;
                continue;
            }
            putCompany.reset();
            putCompany.bind(1, c.id).bind(2, c.name).bind(3, c.tag).bind(4, c.founded).bind(5, c.motd).bind(6, static_cast<i64>(c.gold)).bind(7, c.hall).bind(8, c.hallLeased).bind(9, c.hallPaidUntil);
            if (!putCompany.run()) return false;
            for (size_t i = 0; i < c.members.size(); ++i)
            {
                const auto& m = c.members[i];
                putMember.reset();
                putMember.bind(1, m.account).bind(2, c.id).bind(3, m.name).bind(4, static_cast<i64>(m.rank)).bind(5, m.joined).bind(6, static_cast<i64>(i)).bind(7, m.note);
                putMember.bind(8, m.outDay).bind(9, static_cast<i64>(m.goldOut)).bind(10, static_cast<i64>(m.itemsOut));
                if (!putMember.run()) return false;
            }
            for (size_t i = 0; i < c.vault.size(); ++i)
            {
                const SlotContent& content = c.vault[i];
                putSlot.reset();
                putSlot.bind(1, c.id).bind(2, static_cast<i64>(i));
                if (const auto* st = std::get_if<ItemStack>(&content))
                {
                    putSlot.bind(3, st->item).bind(4, st->variant).bind(5, static_cast<i64>(st->count));
                    putSlot.bindNull(6).bindNull(7).bindNull(8).bindNull(9).bind(10, i64{0}).bind(11, static_cast<i64>(kMaxDurability));
                }
                else if (const auto* g = std::get_if<GearInstance>(&content))
                {
                    putSlot.bind(3, std::string_view()).bind(4, std::string_view()).bind(5, i64{1});
                    putSlot.bind(6, static_cast<i64>(g->uid)).bind(7, g->gear).bind(8, partsToJson(g->parts));
                    putSlot.bind(9, affixesToJson(g->affixes)).bind(10, static_cast<i64>(g->upgrade)).bind(11, static_cast<i64>(g->durability));
                }
                else
                    continue;
                if (!putSlot.run()) return false;
            }
            for (size_t i = 0; i < c.log.size(); ++i)
            {
                putLog.reset();
                putLog.bind(1, c.id).bind(2, static_cast<i64>(i)).bind(3, c.log[i].at).bind(4, c.log[i].text);
                if (!putLog.run()) return false;
            }
        }
    }
    if (!shelves.empty())
    {
        auto delShelf = db.prepare("DELETE FROM vendor_resale WHERE place = ?1;");
        auto putItem = db.prepare(
            "INSERT INTO vendor_resale (place, seq, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability, price, on_from, on_until) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14);");
        for (const ShelfRecord& shelf : shelves)
        {
            delShelf.reset();
            delShelf.bind(1, shelf.place);
            if (!delShelf.run()) return false;
            for (size_t i = 0; i < shelf.items.size(); ++i)
            {
                const ResaleRecord& r = shelf.items[i];
                putItem.reset();
                putItem.bind(1, shelf.place).bind(2, static_cast<i64>(i));
                if (const auto* st = std::get_if<ItemStack>(&r.item))
                {
                    putItem.bind(3, st->item).bind(4, st->variant).bind(5, static_cast<i64>(st->count));
                    putItem.bindNull(6).bindNull(7).bindNull(8).bindNull(9).bind(10, i64{0}).bind(11, static_cast<i64>(kMaxDurability));
                }
                else if (const auto* g = std::get_if<GearInstance>(&r.item))
                {
                    putItem.bind(3, std::string_view()).bind(4, std::string_view()).bind(5, i64{1});
                    putItem.bind(6, static_cast<i64>(g->uid)).bind(7, g->gear).bind(8, partsToJson(g->parts));
                    putItem.bind(9, affixesToJson(g->affixes)).bind(10, static_cast<i64>(g->upgrade)).bind(11, static_cast<i64>(g->durability));
                }
                else
                    continue;
                putItem.bind(12, static_cast<i64>(r.price)).bind(13, r.from).bind(14, r.until);
                if (!putItem.run()) return false;
            }
        }
    }
    if (!market.listings.empty())
    {
        auto del = db.prepare("DELETE FROM market_listings WHERE id = ?1;");
        auto put = db.prepare(
            "INSERT OR REPLACE INTO market_listings (id, seller, seller_name, channel, place, item, variant, count, gear_uid, gear, parts, affixes, upgrade, "
            "durability, price, fee, listed, expires) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18);");
        for (const MarketOp& op : market.listings)
        {
            const ListingRecord& l = op.rec;
            if (op.erase)
            {
                del.reset();
                del.bind(1, l.id);
                if (!del.run()) return false;
                continue;
            }
            put.reset();
            put.bind(1, l.id).bind(2, l.seller).bind(3, l.sellerName).bind(4, static_cast<i64>(l.channel)).bind(5, l.place);
            if (!bindSlot(put, 6, l.item)) continue;
            put.bind(15, static_cast<i64>(l.price)).bind(16, static_cast<i64>(l.fee)).bind(17, l.listed).bind(18, l.expires);
            if (!put.run()) return false;
        }
    }
    if (!market.stalls.empty())
    {
        auto del = db.prepare("DELETE FROM bazaar_stalls WHERE place = ?1;");
        auto put = db.prepare("INSERT OR REPLACE INTO bazaar_stalls (place, town, number, renter, renter_name, rented, paid_until) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7);");
        for (const StallOp& op : market.stalls)
        {
            const StallRecord& s = op.rec;
            del.reset();
            del.bind(1, s.place);
            if (!del.run()) return false;
            if (op.erase) continue;
            put.reset();
            put.bind(1, s.place).bind(2, s.town).bind(3, static_cast<i64>(s.number)).bind(4, s.renter).bind(5, s.renterName).bind(6, s.rented).bind(7, s.paidUntil);
            if (!put.run()) return false;
        }
    }
    if (!market.sales.empty())
    {
        auto put = db.prepare("INSERT INTO market_sales (item_key, count, price, at, channel) VALUES (?1, ?2, ?3, ?4, ?5);");
        auto trim = db.prepare("DELETE FROM market_sales WHERE item_key = ?1 AND id NOT IN "
                               "(SELECT id FROM market_sales WHERE item_key = ?1 ORDER BY id DESC LIMIT ?2);");
        for (const SaleRecord& s : market.sales)
        {
            put.reset();
            put.bind(1, s.key).bind(2, static_cast<i64>(s.count)).bind(3, static_cast<i64>(s.price)).bind(4, s.at).bind(5, static_cast<i64>(s.channel));
            if (!put.run()) return false;
            trim.reset();
            trim.bind(1, s.key).bind(2, static_cast<i64>(kSalesKeptPerItem));
            if (!trim.run()) return false;
        }
    }
    return t.commit();
}

std::vector<ListingRecord> loadListings(Database& db)
{
    std::vector<ListingRecord> out;
    auto s = db.prepare("SELECT id, seller, seller_name, channel, place, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability, "
                        "price, fee, listed, expires FROM market_listings ORDER BY id;");
    while (s.step())
    {
        ListingRecord l;
        l.id = s.getInt(0);
        l.seller = s.getText(1);
        l.sellerName = s.getText(2);
        l.channel = static_cast<u8>(std::clamp<i64>(s.getInt(3), 0, 255));
        l.place = s.getText(4);
        l.item = readSlot(s, 5);
        if (std::holds_alternative<std::monostate>(l.item)) continue;
        l.price = static_cast<u64>(std::max<i64>(1, s.getInt(14)));
        l.fee = static_cast<u64>(std::max<i64>(0, s.getInt(15)));
        l.listed = s.getInt(16);
        l.expires = s.getInt(17);
        out.push_back(std::move(l));
    }
    return out;
}

std::vector<SaleRecord> loadSales(Database& db)
{
    std::vector<SaleRecord> out;
    auto s = db.prepare("SELECT item_key, count, price, at, channel FROM market_sales ORDER BY id;");
    while (s.step())
        out.push_back({s.getText(0), static_cast<u32>(std::clamp<i64>(s.getInt(1), 1, 0xFFFFFFFFll)), static_cast<u64>(std::max<i64>(0, s.getInt(2))), s.getInt(3),
            static_cast<u8>(std::clamp<i64>(s.getInt(4), 0, 255))});
    return out;
}

std::vector<StallRecord> loadStalls(Database& db)
{
    std::vector<StallRecord> out;
    auto s = db.prepare("SELECT place, town, number, renter, renter_name, rented, paid_until FROM bazaar_stalls ORDER BY place;");
    while (s.step())
        out.push_back({s.getText(0), s.getText(1), static_cast<u32>(std::clamp<i64>(s.getInt(2), 0, 0xFFFF)), s.getText(3), s.getText(4), s.getInt(5), s.getInt(6)});
    return out;
}

std::vector<ShelfRecord> loadShelves(Database& db)
{
    std::vector<ShelfRecord> out;
    auto s = db.prepare("SELECT place, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability, price, on_from, on_until "
                        "FROM vendor_resale ORDER BY place, seq;");
    while (s.step())
    {
        std::string place = s.getText(0);
        if (out.empty() || out.back().place != place) out.push_back({std::move(place), {}});
        ResaleRecord r;
        if (!s.isNull(5))
        {
            GearInstance g;
            g.uid = static_cast<u64>(s.getInt(4));
            g.gear = s.getText(5);
            g.parts = partsFromJson(s.getText(6));
            g.affixes = affixesFromJson(s.getText(7));
            g.upgrade = static_cast<i32>(s.getInt(8));
            g.durability = static_cast<i32>(std::clamp<i64>(s.getInt(9), 0, kMaxDurability));
            r.item = std::move(g);
        }
        else
        {
            ItemStack st{s.getText(1), s.getText(2), static_cast<u32>(std::max<i64>(0, s.getInt(3)))};
            if (st.count == 0) continue;
            r.item = std::move(st);
        }
        r.price = static_cast<u32>(std::clamp<i64>(s.getInt(10), 1, 0xFFFFFFFFll));
        r.from = s.getInt(11);
        r.until = s.getInt(12);
        out.back().items.push_back(std::move(r));
    }
    return out;
}

std::vector<CompanyRecord> loadCompanies(Database& db)
{
    std::vector<CompanyRecord> out;
    auto s = db.prepare("SELECT id, name, tag, founded, motd, gold, hall, hall_leased, hall_paid_until FROM companies ORDER BY id;");
    while (s.step())
    {
        CompanyRecord c;
        c.id = s.getInt(0);
        c.name = s.getText(1);
        c.tag = s.getText(2);
        c.founded = s.getInt(3);
        c.motd = s.getText(4);
        c.gold = static_cast<u64>(std::max<i64>(0, s.getInt(5)));
        c.hall = s.getText(6);
        c.hallLeased = s.getInt(7);
        c.hallPaidUntil = s.getInt(8);
        out.push_back(std::move(c));
    }
    auto m = db.prepare("SELECT company, account, name, rank, joined, note, out_day, gold_out, items_out FROM company_members ORDER BY company, seq;");
    size_t at = 0;
    while (m.step())
    {
        const i64 id = m.getInt(0);
        while (at < out.size() && out[at].id < id) ++at;
        if (at == out.size() || out[at].id != id) continue; // an orphan row
        CompanyMemberRecord mb{m.getText(1), m.getText(2), static_cast<u8>(std::clamp<i64>(m.getInt(3), 0, 3)), m.getInt(4), m.getText(5)};
        mb.outDay = m.getInt(6);
        mb.goldOut = static_cast<u64>(std::max<i64>(0, m.getInt(7)));
        mb.itemsOut = static_cast<u32>(std::clamp<i64>(m.getInt(8), 0, 0x7FFFFFFF));
        out[at].members.push_back(std::move(mb));
    }
    // The vault (v13): slot rows; the vector grows to the highest slot used.
    auto b = db.prepare("SELECT company, slot, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability FROM company_bank ORDER BY company, slot;");
    at = 0;
    while (b.step())
    {
        const i64 id = b.getInt(0);
        while (at < out.size() && out[at].id < id) ++at;
        if (at == out.size() || out[at].id != id) continue;
        const i64 slot = b.getInt(1);
        if (slot < 0 || slot >= kVaultMaxSlots) continue;
        SlotContent content;
        if (!b.isNull(6))
        {
            GearInstance g;
            g.uid = static_cast<u64>(b.getInt(5));
            g.gear = b.getText(6);
            g.parts = partsFromJson(b.getText(7));
            g.affixes = affixesFromJson(b.getText(8));
            g.upgrade = static_cast<i32>(b.getInt(9));
            g.durability = static_cast<i32>(std::clamp<i64>(b.getInt(10), 0, kMaxDurability));
            content = std::move(g);
        }
        else
        {
            ItemStack st{b.getText(2), b.getText(3), static_cast<u32>(std::max<i64>(0, b.getInt(4)))};
            if (st.count == 0) continue;
            content = std::move(st);
        }
        auto& v = out[at].vault;
        if (v.size() <= static_cast<size_t>(slot)) v.resize(static_cast<size_t>(slot) + 1);
        v[static_cast<size_t>(slot)] = std::move(content);
    }
    auto l = db.prepare("SELECT company, at, text FROM company_log ORDER BY company, seq;");
    at = 0;
    while (l.step())
    {
        const i64 id = l.getInt(0);
        while (at < out.size() && out[at].id < id) ++at;
        if (at == out.size() || out[at].id != id) continue;
        out[at].log.push_back({l.getInt(1), l.getText(2)});
    }
    return out;
}

std::vector<MailRecord> loadMail(Database& db)
{
    std::vector<MailRecord> out;
    auto s = db.prepare("SELECT id, recipient, sender, sender_name, subject, body, gold, sent_at, read, returned FROM mail ORDER BY id;");
    while (s.step())
    {
        MailRecord m;
        m.id = s.getInt(0);
        m.to = s.getText(1);
        m.from = s.getText(2);
        m.fromName = s.getText(3);
        m.subject = s.getText(4);
        m.body = s.getText(5);
        m.gold = static_cast<u64>(std::max<i64>(0, s.getInt(6)));
        m.sentAt = s.getInt(7);
        m.read = s.getInt(8) != 0;
        m.returned = s.getInt(9) != 0;
        out.push_back(std::move(m));
    }
    auto it = db.prepare("SELECT mail, item, variant, count, gear_uid, gear, parts, affixes, upgrade, durability FROM mail_items ORDER BY mail, seq;");
    size_t at = 0;
    while (it.step())
    {
        const i64 id = it.getInt(0);
        while (at < out.size() && out[at].id < id) ++at;
        if (at == out.size() || out[at].id != id) continue; // an orphan row
        if (!it.isNull(5))
        {
            GearInstance g;
            g.uid = static_cast<u64>(it.getInt(4));
            g.gear = it.getText(5);
            g.parts = partsFromJson(it.getText(6));
            g.affixes = affixesFromJson(it.getText(7));
            g.upgrade = static_cast<i32>(it.getInt(8));
            g.durability = static_cast<i32>(std::clamp<i64>(it.getInt(9), 0, kMaxDurability));
            out[at].items.emplace_back(std::move(g));
        }
        else
        {
            ItemStack st{it.getText(1), it.getText(2), static_cast<u32>(std::max<i64>(0, it.getInt(3)))};
            if (st.count > 0) out[at].items.emplace_back(std::move(st));
        }
    }
    return out;
}

std::optional<std::string> meta(Database& db, std::string_view key)
{
    auto s = db.prepare("SELECT value FROM meta WHERE key = ?1;");
    s.bind(1, key);
    if (!s.step()) return std::nullopt;
    return s.getText(0);
}

bool setMeta(Database& db, std::string_view key, std::string_view value)
{
    auto s = db.prepare("INSERT INTO meta (key, value) VALUES (?1, ?2) ON CONFLICT(key) DO UPDATE SET value = ?2;");
    s.bind(1, key).bind(2, value);
    return s.run();
}

u64 maxGearUid(Database& db)
{
    u64 most = 0;
    for (const char* sql : {"SELECT MAX(gear_uid) FROM inventory;", "SELECT MAX(gear_uid) FROM mail_items;", // gear in the mail too (v9)
             "SELECT MAX(gear_uid) FROM company_bank;",                                                 // and in company vaults (v13)
             "SELECT MAX(gear_uid) FROM vendor_resale;",                                                 // and on pawn shop shelves (v14)
             "SELECT MAX(gear_uid) FROM market_listings;"})                                              // and in the market (v15)
    {
        auto s = db.prepare(sql);
        if (s.step() && !s.isNull(0)) most = std::max(most, static_cast<u64>(s.getInt(0)));
    }
    return most;
}

bool saveParties(Database& db, std::span<const SavedParty> parties, std::span<const SavedRaid> raids)
{
    Transaction t(db);
    if (!t.active() || !db.exec("DELETE FROM party_members; DELETE FROM parties; DELETE FROM raids; DELETE FROM raid_parties; DELETE FROM raid_assistants;")) return false;
    auto pi = db.prepare("INSERT INTO parties (id, leader) VALUES (?1, ?2);");
    auto mi = db.prepare("INSERT INTO party_members (party, account, display, ord) VALUES (?1, ?2, ?3, ?4);");
    for (const auto& p : parties)
    {
        pi.reset();
        pi.bind(1, static_cast<i64>(p.id)).bind(2, p.leader);
        if (!pi.run()) return false;
        for (size_t i = 0; i < p.members.size(); ++i)
        {
            mi.reset();
            mi.bind(1, static_cast<i64>(p.id)).bind(2, p.members[i].first).bind(3, p.members[i].second).bind(4, static_cast<i64>(i));
            if (!mi.run()) return false;
        }
    }
    auto ri = db.prepare("INSERT INTO raids (id, leader) VALUES (?1, ?2);");
    auto rp = db.prepare("INSERT INTO raid_parties (raid, party, ord) VALUES (?1, ?2, ?3);");
    auto ra = db.prepare("INSERT INTO raid_assistants (raid, account) VALUES (?1, ?2);");
    for (const auto& r : raids)
    {
        ri.reset();
        ri.bind(1, static_cast<i64>(r.id)).bind(2, r.leader);
        if (!ri.run()) return false;
        for (size_t i = 0; i < r.parties.size(); ++i)
        {
            rp.reset();
            rp.bind(1, static_cast<i64>(r.id)).bind(2, static_cast<i64>(r.parties[i])).bind(3, static_cast<i64>(i));
            if (!rp.run()) return false;
        }
        for (const auto& account : r.assistants)
        {
            ra.reset();
            ra.bind(1, static_cast<i64>(r.id)).bind(2, account);
            if (!ra.run()) return false;
        }
    }
    return t.commit();
}

std::vector<SavedRaid> loadRaids(Database& db)
{
    std::vector<SavedRaid> out;
    auto rs = db.prepare("SELECT id, leader FROM raids ORDER BY id;");
    while (rs.step()) out.push_back({static_cast<u32>(rs.getInt(0)), rs.getText(1), {}, {}});
    auto ps = db.prepare("SELECT party FROM raid_parties WHERE raid = ?1 ORDER BY ord;");
    auto as = db.prepare("SELECT account FROM raid_assistants WHERE raid = ?1 ORDER BY account;");
    for (auto& r : out)
    {
        ps.reset();
        ps.bind(1, static_cast<i64>(r.id));
        while (ps.step()) r.parties.push_back(static_cast<u32>(ps.getInt(0)));
        as.reset();
        as.bind(1, static_cast<i64>(r.id));
        while (as.step()) r.assistants.push_back(as.getText(0));
    }
    return out;
}

bool saveCreatureTimers(Database& db, std::span<const SavedCreatureTimer> timers)
{
    Transaction t(db);
    if (!t.active()) return false;
    auto s = db.prepare("INSERT OR REPLACE INTO creature_timers (creature, at, place, up) VALUES (?1, ?2, ?3, ?4);");
    for (const auto& c : timers)
    {
        s.reset();
        s.bind(1, c.creature).bind(2, c.at).bind(3, i64{c.place}).bind(4, i64{c.up});
        if (!s.run()) return false;
    }
    return t.commit();
}

std::vector<SavedCreatureTimer> loadCreatureTimers(Database& db)
{
    std::vector<SavedCreatureTimer> out;
    auto s = db.prepare("SELECT creature, at, place, up FROM creature_timers ORDER BY creature;");
    while (s.step()) out.push_back({s.getText(0), s.getDouble(1), static_cast<i32>(s.getInt(2)), s.getInt(3) != 0});
    return out;
}

std::vector<SavedParty> loadParties(Database& db)
{
    std::vector<SavedParty> out;
    auto ps = db.prepare("SELECT id, leader FROM parties ORDER BY id;");
    while (ps.step()) out.push_back({static_cast<u32>(ps.getInt(0)), ps.getText(1), {}});
    auto ms = db.prepare("SELECT account, display FROM party_members WHERE party = ?1 ORDER BY ord;");
    for (auto& p : out)
    {
        ms.reset();
        ms.bind(1, static_cast<i64>(p.id));
        while (ms.step()) p.members.emplace_back(ms.getText(0), ms.getText(1));
    }
    std::erase_if(out, [](const SavedParty& p)
    {
        return p.members.size() < 2;
    });
    return out;
}

bool saveWorldState(Database& db, std::span<const SavedTimer> timers, std::span<const SavedProp> props)
{
    Transaction t(db);
    if (!t.active() || !db.exec("DELETE FROM world_timers; DELETE FROM world_props;")) return false;
    auto ti = db.prepare("INSERT INTO world_timers (x, y, z, from_bits, to_bits, remaining) VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
    for (const auto& tm : timers)
    {
        ti.reset();
        ti.bind(1, i64{tm.x}).bind(2, i64{tm.y}).bind(3, i64{tm.z}).bind(4, i64{tm.from}).bind(5, i64{tm.to}).bind(6, tm.remaining);
        if (!ti.run()) return false;
    }
    auto pi = db.prepare("INSERT OR REPLACE INTO world_props (x, y, z, owner, item, replaced) VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
    for (const auto& p : props)
    {
        pi.reset();
        pi.bind(1, i64{p.x}).bind(2, i64{p.y}).bind(3, i64{p.z}).bind(4, p.owner).bind(5, p.item).bind(6, i64{p.replaced});
        if (!pi.run()) return false;
    }
    return t.commit();
}

void loadWorldState(Database& db, std::vector<SavedTimer>& timers, std::vector<SavedProp>& props)
{
    auto ts = db.prepare("SELECT x, y, z, from_bits, to_bits, remaining FROM world_timers;");
    while (ts.step())
        timers.push_back({static_cast<i32>(ts.getInt(0)), static_cast<i32>(ts.getInt(1)), static_cast<i32>(ts.getInt(2)),
            static_cast<u32>(ts.getInt(3)), static_cast<u32>(ts.getInt(4)), ts.getDouble(5)});
    auto ps = db.prepare("SELECT x, y, z, owner, item, replaced FROM world_props;");
    while (ps.step())
        props.push_back({static_cast<i32>(ps.getInt(0)), static_cast<i32>(ps.getInt(1)), static_cast<i32>(ps.getInt(2)),
            ps.getText(3), ps.getText(4), static_cast<u32>(ps.getInt(5))});
}

int importJsonCharacters(Database& db, const std::filesystem::path& dir)
{
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return 0;
    int imported = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
        const auto text = readFile(entry.path());
        if (!text) continue;
        const auto j = nlohmann::json::parse(*text, nullptr, false);
        if (!j.is_object())
        {
            BQ_LOG_WARN("db", "skipping unreadable character file {}", entry.path().filename().generic_string());
            continue;
        }
        // The file name is the sanitized player name (ADR-0018).
        const std::string display = entry.path().stem().generic_string();
        const std::string key = foldName(display);
        auto exists = db.prepare("SELECT 1 FROM accounts WHERE name = ?1;");
        exists.bind(1, key);
        if (exists.step()) continue;
        AccountRecord a{key, display, {}, {}, unixNow(), 0};
        CharacterRecord c;
        c.cls = j.value("class", std::string());
        c.spec = j.value("spec", std::string());
        c.level = j.value("level", 1);
        c.xp = j.value("xp", 0u);
        if (j.contains("action_bar")) c.actionBar = j["action_bar"].dump();
        Transaction t(db);
        if (!t.active() || !upsertAccount(db, a)) continue;
        // saveCharacters opens its own transaction; insert the one row here instead.
        auto up = db.prepare(
            "INSERT INTO characters (account, class, spec, level, xp, action_bar) VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
        up.bind(1, key).bind(2, c.cls).bind(3, c.spec).bind(4, static_cast<i64>(c.level)).bind(5, static_cast<i64>(c.xp)).bind(6, c.actionBar);
        if (!up.run() || !t.commit()) continue;
        ++imported;
    }
    if (imported) BQ_LOG_INFO("db", "imported {} Stage 4 character file(s) from {}", imported, dir.generic_string());
    return imported;
}

} // namespace store

} // namespace bq::persist
