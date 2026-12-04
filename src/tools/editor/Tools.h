#pragma once
// The Editor's three tabs (Stage 7). The Stamp Builder is in StampTool.h and the Model Builder in
// ModelTool.h; the Animation tab has files, undo and summary panels until milestone 6.
#include "EditorTool.h"
#include "ModelTool.h"
#include "StampTool.h"

#include "bq/edit/AnimDocument.h"

namespace bq::editor
{

class AnimTool final : public DocumentTool<edit::AnimDocument>
{
public:
    AnimTool() { doc.newClip("idle", 1.0f, true); }
    const char* name() const override { return "Animation"; }
    const char* extension() const override { return ".bqanim"; }
    bool frontView() const override { return true; }
    std::filesystem::path folder(const vfs::WorkspacePaths& p) const override { return p.assetsRoot / "animations"; }
    std::filesystem::path suggestedPath(const vfs::WorkspacePaths& p) const override;
    void newDocument() override { doc.newClip("idle", 1.0f, true); }
    std::string openFile(const std::filesystem::path& file) override;
    std::string saveFile(const std::filesystem::path& file) override;
    void drawPanels(EditorContext& ctx) override;

    float time = 0.0f;
};

} // namespace bq::editor
