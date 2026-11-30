#include "EmbeddedAssets.h"

namespace bq::client {

std::unique_ptr<vfs::MemoryFileSource> makeEmbeddedSource() {
    auto src = std::make_unique<vfs::MemoryFileSource>("embedded:client");
#if __has_include("EmbeddedShaders.inc")
#define BQ_EMBED(path, ...) src->add(path, vfs::Bytes(__VA_ARGS__));
#include "EmbeddedShaders.inc"
#undef BQ_EMBED
#endif
    return src;
}

} // namespace bq::client
