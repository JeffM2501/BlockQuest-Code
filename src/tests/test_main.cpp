#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include "bq/core/Log.h"

int main(int argc, char** argv) {
    // Keep test output readable; network tests log at Info otherwise.
    bq::log::setMinLevel(bq::log::Level::Warn);
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
