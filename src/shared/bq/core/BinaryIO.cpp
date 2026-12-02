#include "bq/core/BinaryIO.h"

#include <algorithm>

namespace bq
{

void BinaryWriter::str(std::string_view s)
{
    const size_t n = std::min<size_t>(s.size(), 0xFFFF);
    u16v(static_cast<u16>(n));
    bytes({reinterpret_cast<const u8*>(s.data()), n});
}

std::string BinaryReader::str()
{
    const u16 n = u16v();
    if (!m_ok || remaining() < n)
    {
        m_ok = false;
        m_pos = m_data.size();
        return {};
    }
    std::string s(reinterpret_cast<const char*>(m_data.data() + m_pos), n);
    m_pos += n;
    return s;
}

bool BinaryReader::bytes(std::span<u8> out)
{
    if (remaining() < out.size())
    {
        m_ok = false;
        m_pos = m_data.size();
        return false;
    }
    std::copy_n(m_data.begin() + static_cast<std::ptrdiff_t>(m_pos), out.size(), out.begin());
    m_pos += out.size();
    return true;
}

bool BinaryReader::expectMagic(const char (&tag)[5])
{
    u8 got[4]{};
    if (!bytes(got)) return false;
    if (std::memcmp(got, tag, 4) != 0)
    {
        m_ok = false;
        return false;
    }
    return true;
}

} // namespace bq
