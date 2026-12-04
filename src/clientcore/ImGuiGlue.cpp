#include "ImGuiGlue.h"

#include "gpu/Renderer.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

namespace bq::client
{

namespace
{
bool g_ready = false;
}

bool imguiInit(SDL_Window* window, Renderer& renderer, const char* iniFile, bool docking)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = iniFile;
    // No keyboard navigation: the cursor is always free, so WASD / Space keep driving the player
    // while a window has focus (Space would otherwise press the focused button).
    if (docking) io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();
    if (!ImGui_ImplSDL3_InitForSDLGPU(window)) return false;
    ImGui_ImplSDLGPU3_InitInfo ii;
    ii.Device = renderer.device();
    ii.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(renderer.device(), window);
    if (!ImGui_ImplSDLGPU3_Init(&ii)) return false;
    g_ready = true;
    return true;
}

void imguiProcessEvent(const SDL_Event& ev)
{
    if (g_ready) ImGui_ImplSDL3_ProcessEvent(&ev);
}

void imguiNewFrame()
{
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void imguiShutdown(Renderer& renderer)
{
    if (!g_ready) return;
    SDL_WaitForGPUIdle(renderer.device());
    ImGui_ImplSDL3_Shutdown();
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui::DestroyContext();
    g_ready = false;
}

} // namespace bq::client
