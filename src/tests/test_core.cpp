#include <doctest.h>

#include "bq/core/BinaryIO.h"
#include "bq/core/CommandLine.h"
#include "bq/core/ConsoleInput.h"
#include "bq/core/Hash.h"

using namespace bq;

TEST_CASE("BinaryIO round-trips all primitive types little-endian")
{
    std::vector<u8> buf;
    BinaryWriter w(buf);
    w.magic("TEST");
    w.u8v(0xAB);
    w.u16v(0x1234);
    w.u32v(0xDEADBEEF);
    w.u64v(0x0123456789ABCDEFull);
    w.i32v(-42);
    w.f32v(3.5f);
    w.str("hello");

    CHECK(buf[4] == 0xAB);
    CHECK(buf[5] == 0x34); // little-endian low byte first
    CHECK(buf[6] == 0x12);

    BinaryReader r(buf);
    CHECK(r.expectMagic("TEST"));
    CHECK(r.u8v() == 0xAB);
    CHECK(r.u16v() == 0x1234);
    CHECK(r.u32v() == 0xDEADBEEF);
    CHECK(r.u64v() == 0x0123456789ABCDEFull);
    CHECK(r.i32v() == -42);
    CHECK(r.f32v() == 3.5f);
    CHECK(r.str() == "hello");
    CHECK(r.ok());
    CHECK(r.remaining() == 0);
}

TEST_CASE("BinaryReader fails safely on truncated input")
{
    std::vector<u8> buf{1, 2};
    BinaryReader r(buf);
    CHECK(r.u32v() == 0);
    CHECK_FALSE(r.ok());
    CHECK(r.u8v() == 0); // stays failed, no out-of-bounds read
    CHECK_FALSE(r.ok());

    std::vector<u8> strBuf{10, 0, 'a'}; // claims 10 bytes, has 1
    BinaryReader r2(strBuf);
    CHECK(r2.str().empty());
    CHECK_FALSE(r2.ok());
}

TEST_CASE("CommandLine parses --key value, --key=value and flags")
{
    CommandLine cl(std::vector<std::string>{"prog", "--port", "1234", "--name=bob", "--verbose", "--assets", "../a"});
    CHECK(cl.getIntOr("port", 0) == 1234);
    CHECK(cl.getOr("name", "") == "bob");
    CHECK(cl.has("verbose"));
    CHECK(cl.getOr("assets", "") == "../a");
    CHECK(cl.getIntOr("missing", 7) == 7);
}

TEST_CASE("FNV-1a hash is stable")
{
    static_assert(fnv1a64(std::string_view("")) == 0xcbf29ce484222325ull);
    CHECK(fnv1a64(std::string_view("a")) == 0xaf63dc4c8601ec8cull);
}

TEST_CASE("LineSplitter: console lines arrive in pieces, with either line ending (Stage 16 milestone 10)")
{
    LineSplitter s;
    std::vector<std::string> lines;
    s.feed("pla", lines);
    CHECK(lines.empty());
    s.feed("yers\r\n\n   \nkick \xC3\x89va\x1B\x08\tspam\nsa", lines);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "players");
    CHECK(lines[1] == "kick \xC3\x89va spam"); // UTF-8 kept, control characters not
    s.finish(lines);
    REQUIRE(lines.size() == 3);
    CHECK(lines[2] == "sa");
    s.feed(std::string(5000, 'x') + "\nsave\n", lines);
    REQUIRE(lines.size() == 5);
    CHECK(lines[3].size() == LineSplitter::kMaxLine);
    CHECK(lines[4] == "save");
}
