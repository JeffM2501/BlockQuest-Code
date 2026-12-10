#pragma once
// The VFX tab (docs/VFX.md, docs/TOOLS_EDITOR.md): an assets/vfx/*.json file's effects, each
// effect's light and emitters, every emitter property with curve and gradient editors, and a live
// preview in the 3D view (play, pause, restart, loop, time scale, a moving emitter for trails, the
// tint and radius an ability would play it with). Saving writes the file the client's watcher
// hot-reloads, so a running game picks the change up at once.
#include "EditorTool.h"

#include "bq/edit/VfxDocument.h"
#include "bq/vfx/ParticleSystem.h"

#include <memory>
#include <string>
#include <vector>

namespace bq::editor
{

class VfxTool final : public DocumentTool<edit::VfxDocument>
{
public:
    VfxTool() { doc.newFile(); }
    const char* name() const override { return "VFX"; }
    const char* extension() const override { return ".json"; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "vfx"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override { return folder(p) / "new_effects.json"; }
    void newDocument() override;
    const char* newKind() const override { return "effects file"; }
    // No copies: effect ids are global, a copied file would repeat every one of them.
    std::vector<std::filesystem::path> newTemplates(const vfs::WorkspacePaths&) const override { return {}; }
    void nameNew(const std::string& id) override; // its first effect is vfx.<id>
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;
    void drawViewport(EditorContext& ctx) override;
    void buildScene(EditorContext& ctx, client::FrameView& view) override;
    void applyOptions(const CommandLine& cli) override; // --effect ID, --time SECONDS, --move, --pause
    bool focusBounds(glm::vec3& lo, glm::vec3& hi) const override;

    // Headless (self-test) access to the preview.
    bool selectEffect(const std::string& id);
    void simulate(float seconds, float dt = 1.0f / 60.0f); // advances the preview, peak count in peakParticles
    const vfx::ParticleSystem& preview() const { return m_ps; }
    const std::vector<std::string>& problems() const { return m_problems; }
    const std::string& selected() const { return m_selected; }
    u32 peakParticles = 0;

    // Preview settings.
    bool playing = true;
    bool loop = true;
    float timeScale = 1.0f;
    bool moving = false;      // circles the origin, for trails
    float moveRadius = 3.0f;  // m
    float moveSpeed = 4.0f;   // m/s
    bool alongMotion = false; // play with the motion as the direction (projectiles), else up
    float height = 0.0f;
    float radius = 3.0f;      // the ability radius scale_with_radius emitters use
    float tint[3] = {0.94f, 0.38f, 0.13f}; // sRGB, an ability's "color"

private:
    void refresh();  // re-validates after edits and swaps the preview's definitions
    void checkSprites(); // problems = parse errors + sprites missing from the atlas
    void restart();
    void advance(float dt, const glm::vec3& camera);
    glm::vec3 emitterPos() const;
    glm::vec3 motionDir() const;
    void loadSprites(EditorContext& ctx);

    void drawEffectsPanel(EditorContext& ctx);
    void drawEffectPanel(EditorContext& ctx);
    void drawEmitterPanel(EditorContext& ctx);
    void drawPreviewPanel(EditorContext& ctx);

    std::string m_selected;
    int m_emitter = -1;
    std::shared_ptr<vfx::VfxDefs> m_defs;
    vfx::ParticleSystem m_ps;
    vfx::ParticleDrawList m_draw;
    std::vector<vfx::EffectLight> m_lights;
    vfx::EffectHandle m_handle = 0;
    std::vector<std::string> m_problems, m_parseErrors, m_spriteNames;
    u64 m_revSeen = ~0ull;
    bool m_spritesLoaded = false;
    float m_time = 0.0f, m_angle = 0.0f, m_idle = 0.0f;
    char m_filter[64] = {};
    char m_idBuf[128] = {};
    std::string m_idFor;
};

} // namespace bq::editor
