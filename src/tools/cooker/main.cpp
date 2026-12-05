// BlockQuest asset cooker (Stage 6A, docs/VFS_AND_ASSETS.md): packs assets/ into
// cache/packs/game.bqpak for Release builds, validating the content on the way.
//
//   Cooker [--assets DIR] [--cache DIR] [--out FILE]
//   Cooker --icon-sheet FILE    render every glyph of the UI icon font with its code point (PNG)
//
// scripts\build.ps1 -Config Release runs it after the build; scripts\cook.ps1 runs it alone.
#include "bq/core/Clock.h"
#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "bq/game/AssetCooker.h"
#include "bq/ui/SoftRaster.h"
#include "bq/ui/Ui.h"
#include "bq/vfs/AssetSystem.h"

#include <cstdio>
#include <format>

using namespace bq;

int main(int argc, char** argv)
{
    CommandLine cli(argc, argv);
    vfs::AssetSystem assets;
    if (!vfs::initAssetSystem(assets, cli, nullptr, vfs::AssetMode::Loose)) return 1;
    if (auto sheet = cli.get("icon-sheet"))
    {
        // A contact sheet of the icon font (pick names for assets/ui/theme.json "icons").
        ui::Ui u;
        std::string err;
        if (!u.load(assets.vfs, &err))
        {
            BQ_LOG_ERROR("cooker", "UI: {}", err);
            return 1;
        }
        ui::FontFace* icons = u.font("icons");
        std::vector<u32> cps;
        for (u32 cp = 0xE000; cp < 0xF900 && icons; ++cp)
            if (icons->hasGlyph(cp)) cps.push_back(cp);
        // --icon-range e900-e9ff: just those; --icon-scale 2: bigger glyphs.
        if (auto r = cli.get("icon-range"); r && r->find('-') != std::string::npos)
        {
            const u32 lo = static_cast<u32>(std::stoul(r->substr(0, r->find('-')), nullptr, 16)), hi = static_cast<u32>(std::stoul(r->substr(r->find('-') + 1), nullptr, 16));
            std::erase_if(cps, [&](u32 c)
            {
                return c < lo || c > hi;
            });
        }
        const float scale = std::stof(cli.getOr("icon-scale", "1"));
        const int cols = scale > 1.0f ? 16 : 24, cell = 56;
        const int rows = static_cast<int>((cps.size() + cols - 1) / cols);
        u.setViewport({static_cast<float>(cols * cell) * scale, static_cast<float>(std::max(1, rows) * cell) * scale}, scale);
        ui::DrawList dl;
        u.draw(dl, 0.0);
        for (size_t i = 0; i < cps.size(); ++i)
        {
            const float x = static_cast<float>(static_cast<int>(i) % cols * cell), y = static_cast<float>(static_cast<int>(i) / cols * cell);
            std::string g;
            ui::appendUtf8(g, cps[i]);
            u.drawText(dl, "icons", {x + cell * 0.5f, y + 4.0f}, g, 0xFFFFFFFF, ui::Align::Center);
            u.drawText(dl, "small", {x + cell * 0.5f, y + 34.0f}, std::format("{:x}", cps[i]), 0xD4AF37FF, ui::Align::Center);
        }
        const auto img = ui::rasterize(dl, u.atlas(), static_cast<i32>(static_cast<float>(cols * cell) * scale), static_cast<i32>(static_cast<float>(std::max(1, rows) * cell) * scale), 0x202020FF);
        if (!ui::writePng(img, *sheet)) return 1;
        BQ_LOG_INFO("cooker", "{} icons -> {}", cps.size(), *sheet);
        return 0;
    }
    const auto t0 = Clock::now();
    std::vector<u8> pack;
    const CookReport r = cookAssets(assets.paths.assetsRoot, pack);
    if (!r.ok)
    {
        BQ_LOG_ERROR("cooker", "cook failed: {}", r.error);
        return 1;
    }
    const auto out = cli.has("out") ? std::filesystem::path(cli.getOr("out", "")) : assets.paths.cacheRoot / "packs" / "game.bqpak";
    if (!writePackFile(out, pack))
    {
        BQ_LOG_ERROR("cooker", "could not write {}", out.generic_string());
        return 1;
    }
    BQ_LOG_INFO("cooker", "{}: {} files ({} models and {} clips checked) + {} cooked stamps, {:.1f} MB, content hash {:016x} ({:.0f} ms)",
        out.generic_string(), r.files, r.models, r.clips, r.cookedStamps, static_cast<double>(r.packBytes) / (1024.0 * 1024.0), r.contentHash,
        secondsSince(t0) * 1000.0);
    for (const auto& s : r.skipped) BQ_LOG_DEBUG("cooker", "  skipped {}", s);
    return 0;
}
