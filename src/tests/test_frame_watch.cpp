#include <doctest.h>

#include "bq/core/CommandLine.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/JobSystem.h"
#include "bq/model/AvatarAnim.h"
#include "bq/vfs/AssetSystem.h"

#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace bq;

namespace
{

void spend(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Lines // the watch's own thread writes here too
{
    std::mutex mutex;
    std::vector<std::string> all;
    std::function<void(const std::string&)> sink()
    {
        return [this](const std::string& s)
        {
            std::lock_guard lock(mutex);
            all.push_back(s);
        };
    }
    std::vector<std::string> take()
    {
        std::lock_guard lock(mutex);
        return std::exchange(all, {});
    }
};

double msOf(const FrameWatch& w, std::string_view name)
{
    for (const auto& s : w.sections())
        if (name == s.name) return s.ms;
    return -1.0;
}

} // namespace

TEST_CASE("frame watch: a slow frame is logged with what it did, longest first")
{
    Lines lines;
    FrameWatch w({.what = "tick", .slowMs = 60.0, .stuckSeconds = 0.0, .sink = lines.sink()});
    w.beginFrame();
    {
        BQ_FRAME_SECTION("quick");
    }
    w.endFrame();
    CHECK(lines.take().empty());
    CHECK(w.slowFrames() == 0);

    w.beginFrame();
    {
        BQ_FRAME_SECTION("outer");
        spend(20);
        {
            BQ_FRAME_SECTION("inner");
            spend(80);
        }
        spend(20);
    }
    w.endFrame();
    CHECK(w.slowFrames() == 1);
    // A section's time is without what is inside it, and what comes after that still counts.
    CHECK(msOf(w, "inner") >= 79.0);
    CHECK(msOf(w, "outer") >= 39.0);
    CHECK(msOf(w, "quick") < 0.0);
    const auto said = lines.take();
    REQUIRE(said.size() == 1);
    CHECK(said[0].starts_with("slow tick: "));
    CHECK(said[0].find("(inner ") != std::string::npos);
    CHECK(said[0].find(", outer ") != std::string::npos);
}

TEST_CASE("frame watch: steps follow one another, and end with the section around them")
{
    FrameWatch w({.slowMs = 1e9, .stuckSeconds = 0.0});
    w.beginFrame();
    {
        BQ_FRAME_SECTION("first");
        spend(10);
        FrameWatch::step("second");
        spend(30);
    }
    spend(10);
    w.endFrame();
    CHECK(msOf(w, "first") >= 9.0);
    CHECK(msOf(w, "second") >= 29.0);
    CHECK(msOf(w, "other") >= 9.0);
    // Outside a frame, and on other threads, sections do nothing.
    {
        BQ_FRAME_SECTION("nowhere");
        FrameWatch::step("nowhere either");
    }
    w.beginFrame();
    std::thread([]
    {
        BQ_FRAME_SECTION("another thread");
        spend(5);
    }).join();
    w.endFrame();
    CHECK(msOf(w, "another thread") < 0.0);
    CHECK(msOf(w, "nowhere") < 0.0);
}

TEST_CASE("frame watch: a frame that doesn't end says where it is stuck, while it is")
{
    Lines lines;
    FrameWatch w({.slowMs = 1e9, .stuckSeconds = 0.1, .sink = lines.sink()});
    w.beginFrame();
    {
        BQ_FRAME_SECTION("waiting for the moon");
        for (int i = 0; i < 100; ++i)
        {
            spend(50);
            std::lock_guard lock(lines.mutex);
            if (!lines.all.empty()) break;
        }
        const auto said = lines.take();
        REQUIRE_FALSE(said.empty());
        CHECK(said[0].find("waiting for the moon") != std::string::npos);
    }
    w.endFrame();
    lines.take();
    spend(400); // between frames nothing is stuck
    CHECK(lines.take().empty());
}

TEST_CASE("models and animations read ahead are the ones read on demand")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    model::ModelLibrary plain(assets.vfs), ahead(assets.vfs);
    {
        JobSystem jobs(1);
        ahead.preload(jobs);
        jobs.waitIdle();
    }
    size_t n = 0;
    for (const auto& path : assets.vfs.list("assets:/models"))
    {
        if (!path.ends_with(".bqmodel")) continue;
        constexpr std::string_view root = "assets:/models/";
        const std::string id = path.substr(root.size(), path.size() - root.size() - std::string_view(".bqmodel").size());
        CAPTURE(id);
        const model::Model* a = plain.model(id);
        const model::Model* b = ahead.model(id);
        REQUIRE((a != nullptr) == (b != nullptr));
        if (!a) continue;
        CHECK(a->nodes.size() == b->nodes.size());
        CHECK(a->sockets.size() == b->sockets.size());
        CHECK(ahead.model(id) == b); // and stays where it is
        ++n;
    }
    CHECK(n > 100);
    const auto* a = plain.clips("humanoid");
    const auto* b = ahead.clips("humanoid");
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->named.size() == b->named.size());
    CHECK(a->named.size() > 5);
    // A hot reload reads the files again.
    const u32 generation = ahead.generation();
    ahead.clear();
    CHECK(ahead.generation() != generation);
    CHECK(ahead.model("humanoid") != nullptr);
}
