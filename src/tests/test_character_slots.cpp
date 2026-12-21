#include <doctest.h>

#include "bq/net/Protocol.h"
#include "bq/persist/CharacterStore.h"

using namespace bq;
using namespace bq::persist;
using namespace bq::net;

TEST_CASE("CharacterStore: multi-character slots respect maxCharacters (default 4) and ownership")
{
    Database db;
    REQUIRE(db.open(":memory:"));
    REQUIRE(store::migrate(db));
    CHECK(db.userVersion() == kGameSchemaVersion);

    std::string err;
    REQUIRE(store::upsertPlayerAccount(db, "p_alice", "Alice", 1000));
    REQUIRE(store::upsertPlayerAccount(db, "p_bob", "Bob", 1000));

    // Create 4 characters for Alice (the default limit).
    REQUIRE(store::createCharacterForPlayer(db, "p_alice", "Aria", 4, &err));
    REQUIRE(store::createCharacterForPlayer(db, "p_alice", "Bram", 4, &err));
    REQUIRE(store::createCharacterForPlayer(db, "p_alice", "Cora", 4, &err));
    REQUIRE(store::createCharacterForPlayer(db, "p_alice", "Dorn", 4, &err));
    CHECK(store::countCharactersForPlayer(db, "p_alice") == 4);

    // 5th character must be rejected.
    CHECK_FALSE(store::createCharacterForPlayer(db, "p_alice", "Elda", 4, &err));
    CHECK(err.find("4/4") != std::string::npos);

    // Case-insensitive duplicate name must be rejected for Bob.
    CHECK_FALSE(store::createCharacterForPlayer(db, "p_bob", "aria", 4, &err));
    CHECK(err.find("taken") != std::string::npos);

    // Bob can create his own character and does not see Alice's.
    REQUIRE(store::createCharacterForPlayer(db, "p_bob", "Boblin", 4, &err));
    const auto aliceList = store::listCharactersForPlayer(db, "p_alice");
    const auto bobList = store::listCharactersForPlayer(db, "p_bob");
    REQUIRE(aliceList.size() == 4);
    REQUIRE(bobList.size() == 1);
    CHECK(bobList[0].name == "Boblin");

    // Bob cannot delete Alice's character.
    CHECK_FALSE(store::deleteCharacterForPlayer(db, "p_bob", "aria", &err));
    CHECK(store::countCharactersForPlayer(db, "p_alice") == 4);

    // Alice deletes one character and can then create another.
    REQUIRE(store::deleteCharacterForPlayer(db, "p_alice", "bram", &err));
    CHECK(store::countCharactersForPlayer(db, "p_alice") == 3);
    REQUIRE(store::createCharacterForPlayer(db, "p_alice", "Elda", 4, &err));
    CHECK(store::countCharactersForPlayer(db, "p_alice") == 4);
}

TEST_CASE("Protocol: character-select lobby messages round-trip")
{
    CharacterList list;
    list.maxSlots = 4;
    list.characters.push_back({"aria", "Aria", "warrior", 12});
    list.characters.push_back({"bram", "Bram", "", 1});
    const auto listDec = decodeCharacterList(encode(list));
    REQUIRE(listDec.has_value());
    CHECK(listDec->maxSlots == 4);
    REQUIRE(listDec->characters.size() == 2);
    CHECK(listDec->characters[0].key == "aria");
    CHECK(listDec->characters[0].name == "Aria");
    CHECK(listDec->characters[0].cls == "warrior");
    CHECK(listDec->characters[0].level == 12);
    CHECK(listDec->characters[1].key == "bram");

    CharacterSelect sel{"aria"};
    const auto selDec = decodeCharacterSelect(encode(sel));
    REQUIRE(selDec.has_value());
    CHECK(selDec->key == "aria");

    CharacterCreate cre{"NewHero"};
    const auto creDec = decodeCharacterCreate(encode(cre));
    REQUIRE(creDec.has_value());
    CHECK(creDec->name == "NewHero");

    CharacterDelete del{"aria"};
    const auto delDec = decodeCharacterDelete(encode(del));
    REQUIRE(delDec.has_value());
    CHECK(delDec->key == "aria");

    CharacterActionResult res{false, "Character limit reached (4/4)"};
    const auto resDec = decodeCharacterActionResult(encode(res));
    REQUIRE(resDec.has_value());
    CHECK_FALSE(resDec->ok);
    CHECK(resDec->message == "Character limit reached (4/4)");
}
