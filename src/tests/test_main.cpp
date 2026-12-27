#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include "bq/core/Crash.h"
#include "bq/core/Log.h"

#include <filesystem>
#include <string_view>

int main(int argc, char** argv)
{
    // Keep test output readable; network tests log at Info otherwise.
    bq::log::setMinLevel(bq::log::Level::Warn);
    // test_crash.cpp runs this program again to crash it: --crash-child KIND DIR.
    if (argc == 4 && std::string_view(argv[1]) == "--crash-child")
    {
        const std::filesystem::path dir = argv[3];
        bq::log::openFile(dir / "logs", "child");
        bq::log::hide("a-very-secret-token");
        BQ_LOG_ERROR("test", "about to crash with a-very-secret-token");
        if (!bq::crash::install({.dir = dir / "crashes", .about = "Crash child"})) return 77;
        bq::crash::onPurpose(argv[2]);
        return 0;
    }
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
