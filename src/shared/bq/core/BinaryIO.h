#pragma once
// Little-endian, bounds-checked binary serialization used by every BlockQuest
// binary format (chunks, stamps, packs, network messages).
#include "bq/core/Types.h"

#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

class BinaryWriter
{
public:
    explicit BinaryWriter(std::vector<u8>& out) : m_out(out) {}

    void u8v(u8 v) { m_out.push_back(v); }
    void u16v(u16 v) { writeLE(v); }
    void u32v(u32 v) { writeLE(v); }
    void u64v(u64 v) { writeLE(v); }
    void i32v(i32 v) { writeLE(static_cast<u32>(v)); }
    void f32v(f32 v)
    {
        u32 bits;
        std::memcpy(&bits, &v, 4);
        writeLE(bits);
    }
    void bytes(std::span<const u8> data)
    {
        // resize + memcpy, not insert: GCC 13 misreads insert's bounds (-Warray-bounds).
        if (data.empty()) return;
        const size_t at = m_out.size();
        m_out.resize(at + data.size());
        std::memcpy(m_out.data() + at, data.data(), data.size());
    }
    void str(std::string_view s); // u16 length + bytes (truncated at 65535)
    void magic(const char (&tag)[5]) { bytes({reinterpret_cast<const u8*>(tag), 4}); }

    size_t size() const { return m_out.size(); }

private:
    template <class T>
    void writeLE(T v)
    {
        for (size_t i = 0; i < sizeof(T); ++i) m_out.push_back(static_cast<u8>(v >> (8 * i)));
    }
    std::vector<u8>& m_out;
};

class BinaryReader
{
public:
    explicit BinaryReader(std::span<const u8> data) : m_data(data) {}

    u8 u8v() { return readLE<u8>(); }
    u16 u16v() { return readLE<u16>(); }
    u32 u32v() { return readLE<u32>(); }
    u64 u64v() { return readLE<u64>(); }
    i32 i32v() { return static_cast<i32>(readLE<u32>()); }
    f32 f32v()
    {
        u32 bits = readLE<u32>();
        f32 v;
        std::memcpy(&v, &bits, 4);
        return v;
    }
    std::string str();
    bool bytes(std::span<u8> out);
    bool expectMagic(const char (&tag)[5]);

    // Becomes false on the first out-of-bounds or mismatched read and stays false.
    bool ok() const { return m_ok; }
    size_t remaining() const { return m_data.size() - m_pos; }
    size_t position() const { return m_pos; }

private:
    template <class T>
    T readLE()
    {
        if (remaining() < sizeof(T))
        {
            m_ok = false;
            m_pos = m_data.size();
            return T{};
        }
        T v{};
        for (size_t i = 0; i < sizeof(T); ++i)
            v = static_cast<T>(v | (static_cast<T>(m_data[m_pos + i]) << (8 * i)));
        m_pos += sizeof(T);
        return v;
    }
    std::span<const u8> m_data;
    size_t m_pos = 0;
    bool m_ok = true;
};

} // namespace bq
