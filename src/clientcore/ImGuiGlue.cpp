#include "ImGuiGlue.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <raylib.h>

namespace bq::client
{

namespace
{
bool g_ready = false;
}

bool imguiInit(const char* iniFile, bool docking)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = iniFile;
    // No keyboard navigation: the cursor is always free, so WASD / Space keep driving the player
    // while a window has focus (Space would otherwise press the focused button).
    if (docking) io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();

    // RAYLIB-GAP 3.11: GetWindowHandle() returns HWND on Windows, not GLFWwindow*.
    GLFWwindow* window = glfwGetCurrentContext();
    if (!window) return false;
    // install_callbacks=true chains raylib's GLFW callbacks so both raylib polling and ImGui work.
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) return false;
    if (!ImGui_ImplOpenGL3_Init("#version 430")) return false;
    g_ready = true;
    return true;
}

void imguiNewFrame()
{
    if (!g_ready) return;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void imguiRenderDrawData()
{
    if (!g_ready) return;
    if (ImDrawData* dd = ImGui::GetDrawData())
        ImGui_ImplOpenGL3_RenderDrawData(dd);
}

void imguiShutdown()
{
    if (!g_ready) return;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    g_ready = false;
}

} // namespace bq::client
