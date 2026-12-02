#include "bq/net/NetLibrary.h"

#include "bq/core/Log.h"

#include <enet/enet.h>

#include <mutex>

namespace bq::net
{
namespace
{
std::mutex g_mutex;
int g_refs = 0;
bool g_ok = false;
} // namespace

NetLibrary::NetLibrary()
{
    std::lock_guard lock(g_mutex);
    if (g_refs++ == 0)
    {
        g_ok = enet_initialize() == 0;
        if (!g_ok) BQ_LOG_ERROR("net", "enet_initialize failed");
    }
    m_ok = g_ok;
}

NetLibrary::~NetLibrary()
{
    std::lock_guard lock(g_mutex);
    if (--g_refs == 0 && g_ok)
    {
        enet_deinitialize();
        g_ok = false;
    }
}

} // namespace bq::net
