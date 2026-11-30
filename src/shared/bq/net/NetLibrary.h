#pragma once
// RAII guard for enet_initialize / enet_deinitialize (reference counted, thread-safe).
namespace bq::net {

class NetLibrary {
public:
    NetLibrary();
    ~NetLibrary();
    NetLibrary(const NetLibrary&) = delete;
    NetLibrary& operator=(const NetLibrary&) = delete;
    bool ok() const { return m_ok; }

private:
    bool m_ok = false;
};

} // namespace bq::net
