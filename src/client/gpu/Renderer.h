#pragma once
// SDL_GPU renderer (Stage 0): device + swapchain, animated clear, a debug pipeline loaded
// through the VFS, and the ImGui overlay pass.
#include "bq/core/Types.h"

#include <string>

struct SDL_Window;
struct SDL_GPUDevice;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUShader;
struct ImDrawData;

namespace bq::vfs { class Vfs; }

namespace bq::client {

class Renderer {
public:
    // preferredDriver: "" (SDL default order), "direct3d12" or "vulkan".
    bool init(SDL_Window* window, const vfs::Vfs& vfs, const std::string& preferredDriver, bool debugLayer);
    void shutdown();

    // Renders one frame: clear + debug triangle + ImGui. Returns false if the swapchain was
    // unavailable (minimized window) - not an error.
    bool renderFrame(double timeSeconds, ImDrawData* imgui);

    SDL_GPUDevice* device() const { return m_device; }
    const std::string& driverName() const { return m_driver; }
    const std::string& shaderSource() const { return m_shaderSource; }
    bool hasDebugPipeline() const { return m_debugPipeline != nullptr; }

private:
    SDL_GPUShader* loadShader(const vfs::Vfs& vfs, const char* name, bool vertex);
    bool createDebugPipeline(const vfs::Vfs& vfs);

    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    SDL_GPUGraphicsPipeline* m_debugPipeline = nullptr;
    std::string m_driver;
    std::string m_shaderSource = "none";
    u32 m_width = 0, m_height = 0;
};

} // namespace bq::client
