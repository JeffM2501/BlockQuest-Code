#pragma once
// The Animation tab's glTF import window (docs/TOOLS_EDITOR.md, "Importing animations from glTF"):
// load a .glb / .gltf, map the model's nodes to its bones, tune the retargeting, preview a clip on
// the model and write the chosen animations as .bqanim files. Also `Editor --import-gltf`.
#include "EditorTool.h"

#include "bq/model/Retarget.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace bq::editor
{

class AnimTool;

// Reading the file, mapping it, previewing and importing run on a worker thread, so the Editor
// keeps drawing; the window shows a progress bar with Cancel while one runs.
class GltfImporter
{
public:
    GltfImporter() = default;
    GltfImporter(const GltfImporter&) = delete;
    GltfImporter& operator=(const GltfImporter&) = delete;
    ~GltfImporter(); // cancels and waits for the worker

    bool open = false;
    // Loaded (and previewed) once the model is in: the --gltf and --gltf-anim options.
    std::string pendingFile, pendingAnim;

    void draw(EditorContext& ctx, AnimTool& tool);
    // The source skeleton at the preview time, beside the model, mapped bones in gold.
    void appendSkeleton(model::ModelDrawList& out, const AnimTool& tool) const;
    bool loaded() const { return m_asset != nullptr; }
    bool busy() const { return m_job != nullptr; }

    struct Entry
    {
        bool pick = true;
        std::string name;
        bool loop = false;
    };

private:
    // One piece of background work and what it hands back to the UI thread.
    struct Job
    {
        enum class Kind : u8 { Load, Remap, Preview, Import } kind;
        std::atomic<float> progress{0.0f}; // 0..1; below 0 while the length is unknown
        std::atomic<bool> cancel{false}, done{false};
        std::mutex mutex;
        std::string stage; // under mutex
        void report(std::string s, float p)
        {
            std::lock_guard lock(mutex);
            stage = std::move(s);
            progress = p;
        }
        // Results.
        std::string error, status;
        std::filesystem::path file;
        std::shared_ptr<const model::GltfAsset> asset;
        model::RetargetSettings settings;
        std::vector<Entry> entries;
        std::string modelId;
        i32 anim = -1;
        model::Clip clip;
        std::vector<std::string> notes;
    };
    void start(Job::Kind kind, std::function<void(Job&)> work);
    void poll(EditorContext& ctx, AnimTool& tool); // applies a finished job's results
    // Worker side of Load and Remap: job.asset mapped onto `m` (saved settings when there are some).
    static void mapOnto(Job& job, const model::Model& m, const std::filesystem::path& settingsFile);
    void startLoad(const std::filesystem::path& file, const AnimTool& tool, const vfs::WorkspacePaths* paths);
    void startRemap(const AnimTool& tool, const vfs::WorkspacePaths* paths);
    void startPreview(const AnimTool& tool, size_t anim);
    void startImport(EditorContext& ctx, const AnimTool& tool);
    void drawProgress();
    void drawBones(AnimTool& tool);
    void drawOptions();
    void drawAnimations(AnimTool& tool);

    std::filesystem::path m_file;
    char m_pathBuf[512] = {};
    std::shared_ptr<const model::GltfAsset> m_asset; // shared with the worker, never changed once made
    std::string m_error;
    model::RetargetSettings m_settings;
    std::vector<Entry> m_entries;
    std::string m_mappedFor; // model id the map was made for
    i32 m_previewAnim = -1;
    bool m_previewQueued = false; // a preview waits for the running job
    bool m_importQueued = false;
    bool m_live = true, m_overwrite = false, m_showSkeleton = true;
    std::string m_lastSettings;
    std::vector<std::string> m_notes;
    std::vector<u8> m_exists; // per entry: animations/<model>/<name>.bqanim is there
    double m_existsAt = -1.0;

    std::shared_ptr<Job> m_job;
    std::thread m_thread;

    // The OS file dialog answers on its own thread.
    std::mutex m_dialogMutex;
    std::string m_dialogResult, m_dialogFolder;
};

// Where the settings for one source file on one model are kept between sessions.
std::filesystem::path retargetSettingsFile(const vfs::WorkspacePaths& paths, const std::filesystem::path& source, std::string_view modelId);

// Editor --import-gltf FILE --model ID [--anims a,b] [--settings FILE.json] [--out DIR] [--list]
int importGltf(const std::string& file, const CommandLine& cli, const vfs::WorkspacePaths& paths);

} // namespace bq::editor
