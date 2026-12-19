#pragma once
// Dear ImGui on raylib (GLFW + OpenGL 4.3), shared by Client and Editor. One context per process.

namespace bq::client
{

// Creates the context and both backends (ImGui_ImplGlfw + ImGui_ImplOpenGL3) using raylib's
// GetWindowHandle(). `iniFile` null keeps no imgui.ini (the Client); the Editor passes a path so
// its docking layout survives restarts. `docking` turns on docking.
bool imguiInit(const char* iniFile = nullptr, bool docking = false);
void imguiNewFrame();
void imguiRenderDrawData();
// Tears down the backends and the context. Safe to call twice.
void imguiShutdown();

} // namespace bq::client
