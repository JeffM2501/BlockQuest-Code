#include "bq/persist/RegionFile.h"

#include "bq/core/BinaryIO.h"
#include "bq/core/Log.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>
#include <map>

namespace bq::persist::region
{

namespace
{

constexpr u16 kVersion = 1;
constexpr u32 kMaxBlob = 4u * 1024u * 1024u; // a raw chunk is 128 KB; anything bigger is corrupt

} // namespace

std::filesystem::path fileFor(const std::filesystem::path& dir, i32 rx, i32 rz)
{
    return dir / std::format("r.{}.{}.bqr", rx, rz);
}

// "BQRG" u16 version u16 flags i32 rx i32 rz u32 columnCount
// column[columnCount] { u16 local (x + z*32), u32 version, u8 chunkCount,
//                       chunk[chunkCount] { u8 row, u32 size, bytes } }
std::vector<u8> encode(i32 rx, i32 rz, const std::vector<SavedColumn>& columns)
{
    std::vector<u8> out;
    BinaryWriter w(out);
    w.magic("BQRG");
    w.u16v(kVersion);
    w.u16v(0);
    w.i32v(rx);
    w.i32v(rz);
    w.u32v(static_cast<u32>(columns.size()));
    for (const SavedColumn& c : columns)
    {
        const i32 lx = c.coord.x - rx * kRegionColumns, lz = c.coord.z - rz * kRegionColumns;
        w.u16v(static_cast<u16>(lx + lz * kRegionColumns));
        w.u32v(c.version);
        w.u8v(static_cast<u8>(c.chunks.size()));
        for (const auto& [row, blob] : c.chunks)
        {
            w.u8v(row);
            w.u32v(static_cast<u32>(blob.size()));
            w.bytes(blob);
        }
    }
    return out;
}

std::optional<std::vector<SavedColumn>> decode(std::span<const u8> data, i32 rx, i32 rz)
{
    BinaryReader r(data);
    if (!r.expectMagic("BQRG") || r.u16v() != kVersion) return std::nullopt;
    r.u16v(); // flags
    if (r.i32v() != rx || r.i32v() != rz) return std::nullopt;
    const u32 count = r.u32v();
    if (!r.ok() || count > static_cast<u32>(kRegionColumns * kRegionColumns)) return std::nullopt;
    std::vector<SavedColumn> out;
    out.reserve(count);
    for (u32 i = 0; i < count; ++i)
    {
        SavedColumn c;
        const u16 local = r.u16v();
        if (local >= kRegionColumns * kRegionColumns) return std::nullopt;
        c.coord = {rx * kRegionColumns + local % kRegionColumns, rz * kRegionColumns + local / kRegionColumns};
        c.version = r.u32v();
        const u8 chunks = r.u8v();
        if (!r.ok() || chunks > kChunkRows) return std::nullopt;
        for (u8 k = 0; k < chunks; ++k)
        {
            const u8 row = r.u8v();
            const u32 size = r.u32v();
            if (!r.ok() || row >= kChunkRows || size > kMaxBlob || size > r.remaining()) return std::nullopt;
            std::vector<u8> blob(size);
            if (!r.bytes(blob)) return std::nullopt;
            c.chunks.emplace_back(row, std::move(blob));
        }
        out.push_back(std::move(c));
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return out;
}

std::optional<std::vector<SavedColumn>> read(const std::filesystem::path& file, i32 rx, i32 rz)
{
    std::ifstream f(file, std::ios::binary);
    if (!f) return std::vector<SavedColumn>{}; // no file: nothing saved there yet
    std::vector<u8> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto cols = decode(data, rx, rz);
    if (!cols) BQ_LOG_ERROR("world", "region file {} is corrupt", file.generic_string());
    return cols;
}

bool write(const std::filesystem::path& file, i32 rx, i32 rz, const std::vector<SavedColumn>& columns)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    const auto data = encode(rx, rz, columns);
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f)
        {
            BQ_LOG_ERROR("world", "could not write {}", tmp.generic_string());
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec)
    {
        BQ_LOG_ERROR("world", "could not replace {}: {}", file.generic_string(), ec.message());
        return false;
    }
    return true;
}

bool update(const std::filesystem::path& dir, std::vector<SavedColumn> changed)
{
    std::map<std::pair<i32, i32>, std::vector<SavedColumn>> byRegion;
    for (auto& c : changed) byRegion[{regionOf(c.coord.x), regionOf(c.coord.z)}].push_back(std::move(c));
    bool ok = true;
    for (auto& [rc, cols] : byRegion)
    {
        const auto file = fileFor(dir, rc.first, rc.second);
        auto existing = read(file, rc.first, rc.second);
        if (!existing)
        {
            // Keep the corrupt file for inspection; the new one starts from what we have now.
            std::error_code ec;
            std::filesystem::rename(file, std::filesystem::path(file).concat(".corrupt"), ec);
            existing.emplace();
        }
        for (auto& c : cols)
        {
            auto it = std::find_if(existing->begin(), existing->end(), [&](const SavedColumn& e)
            {
                return e.coord == c.coord;
            });
            if (it != existing->end()) *it = std::move(c);
            else existing->push_back(std::move(c));
        }
        ok = write(file, rc.first, rc.second, *existing) && ok;
    }
    return ok;
}

SavedColumns loadAll(const std::filesystem::path& dir)
{
    SavedColumns out;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
    {
        if (!e.is_regular_file() || e.path().extension() != ".bqr") continue;
        int rx = 0, rz = 0;
        if (std::sscanf(e.path().filename().generic_string().c_str(), "r.%d.%d.bqr", &rx, &rz) != 2) continue;
        if (auto cols = read(e.path(), rx, rz))
            for (auto& c : *cols) out[c.coord] = std::move(c);
    }
    if (!out.empty()) BQ_LOG_INFO("world", "{} edited column(s) on disk in {}", out.size(), dir.generic_string());
    return out;
}

} // namespace bq::persist::region
