// Stage 17 milestone 9: kept log files, secrets that stay out of them, and crash reports
// (docs/CRASH_REPORTS.md). The crashes are real: this program runs itself again and crashes that.
#include <doctest.h>

#include "bq/core/Crash.h"
#include "bq/core/Log.h"
#include "bq/core/Platform.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace bq;
namespace fs = std::filesystem;

namespace
{

struct TempDir
{
    fs::path path;
    explicit TempDir(const std::string& name) : path(fs::temp_directory_path() / std::format("bq_{}_{}", name, platform::processId()))
    {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string readAll(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

std::vector<fs::path> list(const fs::path& dir)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}

int runCrashChild(const std::string& kind, const fs::path& dir)
{
#if defined(_WIN32)
    const std::string exe = (platform::executableDir() / "Tests.exe").string();
    // cmd takes the outer quotes off.
    return std::system(std::format("\"\"{}\" --crash-child {} \"{}\" >NUL 2>&1\"", exe, kind, dir.string()).c_str());
#else
    const std::string exe = fs::read_symlink("/proc/self/exe").string();
    return std::system(std::format("ulimit -c 0; \"{}\" --crash-child {} \"{}\" >/dev/null 2>&1", exe, kind, dir.string()).c_str());
#endif
}

} // namespace

TEST_CASE("Log file: every line is kept, and only the last files")
{
    TempDir tmp("logs");
    std::ofstream(tmp.path / "client_notes.log") << "mine"; // not one of ours: stays
    std::ofstream(tmp.path / "server_20200101_000000_001_1.log") << "another program's";
    for (int i = 0; i < 7; ++i) std::ofstream(tmp.path / std::format("client_2020010{}_000000_001_1.log", i + 1)) << "old";

    REQUIRE(log::openFile(tmp.path, "client", {.keep = 5}));
    const fs::path file = log::filePath();
    BQ_LOG_ERROR("test", "a line of the log test");
    CHECK(readAll(file).find("[test] a line of the log test\n") != std::string::npos); // there at once, not at the end
    log::closeFile();
    CHECK(log::filePath().empty());

    const auto files = list(tmp.path);
    CHECK(files.size() == 5 + 2);
    CHECK(fs::exists(file));
    CHECK_FALSE(fs::exists(tmp.path / "client_20200103_000000_001_1.log"));
    CHECK(fs::exists(tmp.path / "client_20200104_000000_001_1.log"));
    CHECK(fs::exists(tmp.path / "client_notes.log"));
    CHECK(fs::exists(tmp.path / "server_20200101_000000_001_1.log"));
}

TEST_CASE("Log file: a long log goes on in a new file")
{
    TempDir tmp("logs_long");
    REQUIRE(log::openFile(tmp.path, "server", {.keep = 3, .maxBytes = 200}));
    for (int i = 0; i < 12; ++i) BQ_LOG_ERROR("test", "line {} of a log that is too long, {}", i, std::string(80, '.'));
    const fs::path last = log::filePath();
    log::closeFile();
    const auto files = list(tmp.path);
    CHECK(files.size() == 3);
    CHECK(files.back() == last);
    std::string all;
    for (const auto& f : files) all += readAll(f);
    CHECK(all.find("line 11 of") != std::string::npos);
    CHECK(all.find("line 0 of") == std::string::npos);

    std::ofstream(tmp.path / "a_file") << "x";
    CHECK_FALSE(log::openFile(tmp.path / "a_file", "server")); // no folder there: goes on without
    CHECK(log::filePath().empty());
}

TEST_CASE("Log file: a registered secret is never written")
{
    TempDir tmp("logs_secret");
    REQUIRE(log::openFile(tmp.path, "client"));
    log::hide("tok_0123456789abcdef");
    log::hide("short"); // too short to hide without hiding words
    BQ_LOG_ERROR("test", "bad answer: token=tok_0123456789abcdef&again=tok_0123456789abcdef short");
    const std::string text = readAll(log::filePath());
    log::closeFile();
    CHECK(text.find("token=[hidden]&again=[hidden] short") != std::string::npos);
    CHECK(text.find("0123456789") == std::string::npos);
}

TEST_CASE("Crash reports: a crash leaves a report that names the function")
{
    struct Kind
    {
        const char *name, *function, *text;
    };
    for (const Kind& k : {Kind{"null", "crashNullPointer", "bad pointer"}, Kind{"thread", "crashNullPointer", "bad pointer"},
             Kind{"abort", "crashAbort", "gave up"}, Kind{"throw", "crashException", "thrown on purpose"},
             Kind{"overflow", "crashStackOverflow", "stack overflow"}})
    {
        CAPTURE(k.name);
        TempDir tmp(std::format("crash_{}", k.name));
        CHECK(runCrashChild(k.name, tmp.path) != 0);
        const auto report = crash::unseenReport(tmp.path / "crashes");
        REQUIRE(report);
        const std::string text = readAll(*report / "report.txt");
        CAPTURE(text);
        CHECK(text.find("Crash child") != std::string::npos);
        CHECK(text.find(k.function) != std::string::npos);
        CHECK(text.find(k.text) != std::string::npos);
        CHECK(text.find("about to crash with [hidden]") != std::string::npos); // the last error line
        const std::string log = readAll(*report / "last.log");
        CHECK(log.find("about to crash with [hidden]") != std::string::npos);
        CHECK((text + log).find("a-very-secret-token") == std::string::npos);
#if defined(_WIN32)
        CHECK(fs::file_size(*report / "crash.dmp") > 10000);
        CHECK(fs::file_size(*report / "crash.dmp") < 5'000'000);
#endif
        crash::markSeen(tmp.path / "crashes");
        CHECK_FALSE(crash::unseenReport(tmp.path / "crashes"));
        CHECK(fs::exists(*report / "report.txt")); // told about, still there
    }
}

TEST_CASE("Crash reports: only the last five are kept, and nothing without a crash")
{
    TempDir tmp("crash_keep");
    for (int i = 1; i <= 7; ++i) fs::create_directories(tmp.path / "crashes" / std::format("crash_2020010{}_000000_1", i));
    fs::create_directories(tmp.path / "crashes" / "mine");
    CHECK(runCrashChild("nothing", tmp.path) == 0);
    const auto left = list(tmp.path / "crashes");
    CHECK(left.size() == 5 + 1);
    CHECK(left.front().filename() == "crash_20200103_000000_1");
    CHECK_FALSE(crash::unseenReport(tmp.path / "crashes"));
    CHECK_FALSE(crash::unseenReport(tmp.path / "nowhere"));
}
