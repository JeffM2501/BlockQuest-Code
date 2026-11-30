#pragma once
#include "bq/core/Log.h"

#include <cstdlib>

// BQ_ASSERT is active in Debug/Dev builds and compiled out in Release.
#if defined(BQ_DEV)
#define BQ_ASSERT(cond)                                                                   \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            ::bq::log::write(::bq::log::Level::Error, "assert",                           \
                             "Assertion failed: " #cond " (" __FILE__ ")");               \
            std::abort();                                                                 \
        }                                                                                 \
    } while (0)
#else
#define BQ_ASSERT(cond) ((void)0)
#endif
