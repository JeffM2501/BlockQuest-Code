#pragma once
// Dear ImGui on SDL3 + SDL_GPU, shared by Client and Editor (Stage 7). One context per process.
union SDL_Event;
struct SDL_Window;

namespace bq::client
{

class Renderer;

// Creates the context and both backends. `iniFile` null keeps no imgui.ini (the Client); the
// Editor passes a path so its docking layout survives restarts. `docking` turns on docking.
bool imguiInit(SDL_Window* window, Renderer& renderer, const char* iniFile = nullptr, bool docking = false);
void imguiProcessEvent(const SDL_Event& ev);
void imguiNewFrame();
// Waits for the GPU, then tears down the backends and the context. Safe to call twice.
void imguiShutdown(Renderer& renderer);

} // namespace bq::client
