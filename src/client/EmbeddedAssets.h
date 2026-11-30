#pragma once
#include "bq/vfs/MemoryFileSource.h"

#include <memory>

namespace bq::client {

// Files compiled into the Client binary (fallback shaders), mounted at embedded:/.
std::unique_ptr<vfs::MemoryFileSource> makeEmbeddedSource();

} // namespace bq::client
