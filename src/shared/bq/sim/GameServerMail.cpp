// Stage 12 mail (docs/SOCIAL.md#mail): letters with a subject, a body, gold and up to six items,
// to any player, online or not. Unclaimed letters go back to their sender after 30 days; returned
// ones are deleted 30 days later with what they carry. Sending and taking change gold or items
// in two places, so each is written with the character rows in one transaction
// (flushCharacters: m_mailOps rides along with the rows). Sending, taking and returning need a
// mailbox within 6 blocks (milestone 4); every town has one.
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"

#include <algorithm>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr i64 kMailKeep = 30LL * 24 * 3600; // seconds a letter waits (and a returned one, again)

net::ActionResult fail(u32 requestId, std::string msg) { return {requestId, false, std::move(msg)}; }
net::ActionResult done(u32 requestId, std::string msg = {}) { return {requestId, true, std::move(msg)}; }

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }

bool carries(const persist::MailRecord& m) { return m.gold > 0 || !m.items.empty(); }

// Sending, taking and returning need a mailbox this close (the client's window closes past it);
// reading and deleting work anywhere (/mail lists the mailbox in chat).
constexpr i32 kMailboxReach = 6;
constexpr const char* kNoMailbox = "Find a mailbox: every town has one";

std::string carriedText(u64 gold, size_t items)
{
    std::string s;
    if (gold) s = std::format("{} gold", gold);
    if (items) s += std::format("{}{} item{}", s.empty() ? "" : " and ", items, items == 1 ? "" : "s");
    return s;
}

} // namespace

size_t GameServer::inboxSize(std::string_view account) const
{
    return static_cast<size_t>(std::count_if(m_mail.begin(), m_mail.end(), [&](const auto& kv)
    { return kv.second.to == account; }));
}

bool GameServer::ignoresAccount(const std::string& account, const std::string& other)
{
    if (Player* o = playerByName(account)) return ignoring(*o, other);
    std::vector<std::string> list;
    if (auto it = m_characters.find(account); it != m_characters.end()) list = it->second.ignores;
    else if (m_dbRead)
    {
        if (auto rec = persist::store::loadCharacter(*m_dbRead, account)) list = std::move(rec->ignores);
    }
    return std::find(list.begin(), list.end(), other) != list.end();
}

void GameServer::putMail(persist::MailRecord m)
{
    if (Player* o = playerByName(m.to)) o->mailDirty = true;
    m_mailOps.push_back({false, m});
    m_mail[m.id] = std::move(m);
}

void GameServer::eraseMail(i64 id)
{
    auto it = m_mail.find(id);
    if (it == m_mail.end()) return;
    if (Player* o = playerByName(it->second.to)) o->mailDirty = true;
    m_mailOps.push_back({true, it->second});
    m_mail.erase(it);
}

void GameServer::returnMail(persist::MailRecord& m, i64 now)
{
    const std::string back = m.from;
    if (carries(m)) audit("mail_returned", m.to, back, auditDetail({{"subject", m.subject}, {"gold", m.gold}, {"items", auditItems(m.items, m_content.items)}, {"letter", m.id}}));
    if (Player* o = playerByName(m.to)) o->mailDirty = true; // it leaves this mailbox
    m.fromName = displayNameOf(m.to);
    m.from = m.to;
    m.to = back;
    m.returned = true;
    m.read = false;
    m.sentAt = now;
    if (Player* s = playerByName(back)) systemChat(*s, std::format("Your letter \"{}\" came back from {}.", m.subject, m.fromName));
    putMail(m);
    mailArrived(m);
}

void GameServer::mailArrived(const persist::MailRecord& m)
{
    const Player* o = playerByName(m.to);
    m_events.emit(GameEvent::OnMailReceived, {{"player", static_cast<double>(o ? o->id : 0)}, {"to", displayNameOf(m.to)}, {"from", m.fromName}, {"subject", m.subject}, {"gold", static_cast<double>(m.gold)}, {"items", static_cast<double>(m.items.size())}, {"returned", m.returned}, {"mail", static_cast<double>(m.id)}});
}

void GameServer::handleMailSend(Player& p, const net::MailSend& m)
{
    if (const std::string muted = mutedText(p); !muted.empty()) // Stage 16: by a moderator
    {
        m_host.send(p.clientId, net::Channel::Control, net::encode(net::ActionResult{m.requestId, false, muted}), true);
        return;
    }
    if (!socialAllowance(p)) // milestone 13: letters share the invites' allowance
    {
        m_host.send(p.clientId, net::Channel::Control, net::encode(net::ActionResult{m.requestId, false, kSlowDown}), true);
        return;
    }
    net::ActionResult r = runMailSend(p, m);
    if (r.ok) p.socialTokens -= 1.0;
    if (!r.ok) BQ_LOG_DEBUG("server", "{}: mail failed: {}", p.name, r.message);
    m_host.send(p.clientId, net::Channel::Control, net::encode(r), true);
}

net::ActionResult GameServer::runMailSend(Player& p, const net::MailSend& m)
{
    const u32 id = m.requestId;
    if (p.account.empty()) return fail(id, "Mail needs a saved character");
    if (!m_cfg.communityLoad && !nearStation(p, "mailbox", kMailboxReach)) return fail(id, kNoMailbox);
    if (m.to.empty()) return fail(id, "Whose name?");
    const std::string to = persist::foldName(m.to);
    if (to == p.account) return fail(id, "You can't mail yourself");
    if (!m_accounts.contains(to)) return fail(id, std::format("Nobody called {} plays here", m.to));
    const std::string name = displayNameOf(to);
    if (m.gold > net::kMailGoldMax) return fail(id, std::format("At most {} gold in a letter", net::kMailGoldMax));
    if (m.items.size() > net::kMailItemsMax) return fail(id, std::format("At most {} items in a letter", net::kMailItemsMax));
    if (inboxSize(to) >= net::kInboxMax) return fail(id, name + "'s mailbox is full");
    if (ignoresAccount(to, p.account)) return fail(id, name + " isn't accepting your mail");

    // The attachments: whole bag slots, or part of a stack; each slot once.
    Inventory bag = p.inv;
    std::vector<SlotContent> items;
    std::vector<int> seen;
    for (const auto& [slot, count] : m.items)
    {
        if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(bag.at(slot))) return fail(id, "Attach items from your bag");
        if (std::find(seen.begin(), seen.end(), slot) != seen.end()) return fail(id, "Each bag slot once");
        seen.push_back(slot);
        SlotContent c = bag.at(slot);
        if (auto* st = std::get_if<ItemStack>(&c); st && count > 0 && count < st->count)
        {
            ItemStack keep = *st;
            keep.count -= count;
            st->count = count;
            bag.set(slot, keep);
        }
        else
        {
            if (auto* st2 = std::get_if<ItemStack>(&c); st2 && count > st2->count) return fail(id, "You don't have that many");
            bag.set(slot, std::monostate{});
        }
        items.push_back(std::move(c));
    }
    const u64 postage = m_cfg.communityLoad ? 0 : net::kMailPostage + net::kMailPostagePerItem * items.size(); // free in the load test
    if (p.gold < m.gold + postage)
        return fail(id, m.gold ? std::format("You need {} gold ({} and {} postage)", m.gold + postage, m.gold, postage) : std::format("Postage is {} gold", postage));

    persist::MailRecord letter;
    letter.id = m_nextMailId++;
    letter.to = to;
    letter.from = p.account;
    letter.fromName = p.name;
    letter.subject = m.subject.empty() ? std::string("(no subject)") : m.subject;
    letter.body = m.body;
    letter.gold = m.gold;
    letter.items = std::move(items);
    letter.sentAt = unixNow();
    const size_t nItems = letter.items.size();
    const std::string subject = letter.subject;
    const persist::MailRecord sent = letter;
    p.inv = std::move(bag);
    p.gold -= m.gold + postage;
    m_gold.sunk("postage", postage);
    p.characterSent = false;
    p.saveDirty = p.inventorySaveDirty = true;
    audit("mail_sent", p.account, to, auditDetail({{"subject", subject}, {"gold", sent.gold}, {"items", auditItems(sent.items, m_content.items)}, {"letter", sent.id}}));
    putMail(std::move(letter));
    flushCharacters(false); // the letter and the sender's gold and bag, in one transaction
    if (Player* o = playerByName(to)) systemChat(*o, std::format("New mail from {}: {}", p.name, subject));
    mailArrived(sent);
    BQ_LOG_INFO("server", "mail: {} -> {}: {} gold, {} item(s)", p.name, name, m.gold, nItems);
    const std::string what = carriedText(m.gold, nItems);
    return done(id, std::format("Sent to {}{} ({} gold postage)", name, what.empty() ? "" : " with " + what, postage));
}

net::ActionResult GameServer::runMailAction(Player& p, const net::PlayerAction& a)
{
    const u32 rid = a.requestId;
    auto it = m_mail.find(a.intAt(0));
    if (it == m_mail.end() || it->second.to != p.account) return fail(rid, "No such letter");
    persist::MailRecord m = it->second;
    switch (a.kind)
    {
        case net::ActionKind::MailRead:
            if (m.read) return done(rid);
            m.read = true;
            putMail(std::move(m));
            flushCharacters(false);
            return done(rid);
        case net::ActionKind::MailTake:
        {
            if (!carries(m)) return fail(rid, "It carries nothing");
            if (!nearStation(p, "mailbox", kMailboxReach)) return fail(rid, kNoMailbox);
            Inventory bag = p.inv;
            for (const auto& c : m.items)
            {
                if (const auto* st = std::get_if<ItemStack>(&c))
                {
                    if (bag.add(*st, m_content.items) > 0) return fail(rid, "Make room in your bag first");
                }
                else if (const auto* g = std::get_if<GearInstance>(&c))
                {
                    if (!bag.addGear(*g)) return fail(rid, "Make room in your bag first");
                }
            }
            const std::string what = carriedText(m.gold, m.items.size());
            p.inv = std::move(bag);
            p.gold += m.gold;
            p.characterSent = false;
            p.saveDirty = p.inventorySaveDirty = true;
            nlohmann::json d{{"subject", m.subject}, {"gold", m.gold}, {"items", auditItems(m.items, m_content.items)}, {"letter", m.id}};
            if (m.from.empty()) d["other"] = m.fromName;
            audit("mail_taken", p.account, m.from, auditDetail(d));
            m.gold = 0;
            m.items.clear();
            m.read = true;
            putMail(std::move(m));
            flushCharacters(false); // the claim and the character, in one transaction
            return done(rid, "Took " + what);
        }
        case net::ActionKind::MailDelete:
            if (carries(m)) return fail(rid, "Take what it carries first");
            eraseMail(m.id);
            flushCharacters(false);
            return done(rid, "Deleted");
        case net::ActionKind::MailReturn:
        {
            if (m.returned) return fail(rid, "It has already come back once");
            if (!nearStation(p, "mailbox", kMailboxReach)) return fail(rid, kNoMailbox);
            if (m.from.empty() || !m_accounts.contains(m.from)) return fail(rid, "There's nobody to return it to");
            const std::string back = m.fromName;
            returnMail(m, unixNow());
            flushCharacters(false);
            return done(rid, "Returned to " + back);
        }
        default: return fail(rid, "Not a mail action");
    }
}

void GameServer::sendMailState(Player& p)
{
    p.mailDirty = false;
    const i64 now = unixNow();
    net::MailState s;
    for (auto it = m_mail.rbegin(); it != m_mail.rend() && s.letters.size() < net::kInboxMax; ++it)
    {
        const auto& m = it->second;
        if (m.to != p.account) continue;
        net::MailState::Letter l;
        l.id = static_cast<u32>(m.id);
        l.from = m.fromName;
        l.subject = m.subject;
        l.body = m.body;
        l.gold = static_cast<u32>(std::min<u64>(m.gold, net::kMailGoldMax));
        l.items = m.items;
        l.flags = static_cast<u8>((m.read ? net::MailState::kRead : 0) | (m.returned ? net::MailState::kReturned : 0));
        l.expiresIn = static_cast<u32>(std::clamp<i64>(m.sentAt + kMailKeep - now, 0, kMailKeep));
        s.letters.push_back(std::move(l));
    }
    const auto bytes = net::encode(s);
    m_socialBytes += bytes.size(); // milestone 13: the load test reports it
    m_host.send(p.clientId, net::Channel::Control, bytes, true);
}

void GameServer::sweepMail()
{
    const i64 now = unixNow();
    std::vector<i64> due;
    for (const auto& [id, m] : m_mail)
        if (now - m.sentAt >= kMailKeep) due.push_back(id);
    if (due.empty()) return;
    size_t back = 0, gone = 0;
    for (i64 id : due)
    {
        persist::MailRecord m = m_mail[id];
        if (!m.returned && carries(m) && !m.from.empty() && m_accounts.contains(m.from))
        {
            returnMail(m, now);
            ++back;
        }
        else
        {
            eraseMail(id); // read letters, returned ones (with what they carry), and orphans
            ++gone;
        }
    }
    flushCharacters(false);
    BQ_LOG_INFO("server", "mail: {} letter(s) went back unclaimed, {} expired", back, gone);
}

void GameServer::ageMail(i64 seconds)
{
    for (auto& [_, m] : m_mail) m.sentAt -= seconds;
    sweepMail();
}

} // namespace bq::sim
