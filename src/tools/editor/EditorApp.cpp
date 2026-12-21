#include "EditorApp.h"
#include "GltfImport.h"

#include "EmbeddedAssets.h"
#include "ImGuiGlue.h"
#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/render/AtlasPacker.h"

#include <SDL3/SDL.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <imgui.h>
#include <imgui_internal.h> // DockBuilder, for the default layout

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>

namespace bq::editor
{

namespace
{

constexpr size_t kMaxRecent = 12;

ImVec2 iv(glm::vec2 p) { return {p.x, p.y}; }

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// True when an ImGui panel, menu, popup, toolbar, or active widget owns the mouse (excluding
// ImGuizmo's NoInputs overlay window, which requests WantCaptureMouse while hovering a handle).
bool imguiOwnsMouse()
{
    return ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByPopup) || ImGui::IsAnyItemActive() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
}

} // namespace

// ---- lifetime ----------------------------------------------------------------------------------

int EditorApp::run()
{
    if (auto file = m_cli.get("dump")) return dumpAsset(*file);
    if (auto in = m_cli.get("import")) return importModel(*in, m_cli.getOr("out", ""));
    if (!initContent()) return 1;
    if (m_cli.has("selftest")) return runSelfTest(*m_content, m_assets.paths);
    if (auto in = m_cli.get("import-gltf")) return importGltf(*in, m_cli, m_assets.paths);
    if (!initWindow())
    {
        shutdown();
        return 1;
    }
    if (auto file = m_cli.get("open"))
    {
        openFile(*file);
        tool().applyOptions(m_cli);
    }
    if (auto g = m_cli.get("gizmo"))
    {
        const std::string mode = lower(*g);
        if (mode == "select") m_gizmo.mode = GizmoMode::Select;
        else if (mode == "translate" || mode == "move") m_gizmo.mode = GizmoMode::Move;
        else if (mode == "rotate") m_gizmo.mode = GizmoMode::Rotate;
        else if (mode == "scale") m_gizmo.mode = GizmoMode::Scale;
        else if (mode == "bounds") m_gizmo.mode = GizmoMode::Bounds;
    }
    if (m_cli.has("new")) openNewDialog(); // for screenshots of the dialog

    u64 last = SDL_GetTicksNS();
    const u64 start = last;
    const int quitAfter = m_cli.getIntOr("quit-after", 0); // seconds; smoke tests
    u64 frames = 0;
    while (m_running)
    {
        if (quitAfter > 0 && SDL_GetTicksNS() - start > static_cast<u64>(quitAfter) * 1000000000ull)
        {
            BQ_LOG_INFO("editor", "quit after {} s, {} frames", quitAfter, frames);
            break;
        }
        ++frames;
        if (frames == 20)
            if (auto shot = m_cli.get("screenshot")) m_renderer.captureNextFrame(*shot); // after the layout settles
        m_mouseLeftClicked = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) handleEvent(ev);
        const u64 now = SDL_GetTicksNS();
        const float dt = std::min(0.1f, static_cast<float>(now - last) * 1e-9f);
        last = now;
        frame(dt);
    }
    shutdown();
    return 0;
}

bool EditorApp::initContent()
{
    // The Editor always works on the loose assets/ folder, whatever the build.
    if (!vfs::initAssetSystem(m_assets, m_cli, client::makeEmbeddedSource(), vfs::AssetMode::Loose)) return false;
    std::string err;
    m_content = loadGameContent(m_assets.vfs, &err);
    if (!m_content)
    {
        BQ_LOG_ERROR("editor", "content load failed: {}", err);
        return false;
    }
    m_textures.load(m_assets.paths.assetsRoot / "textures" / "models", m_assets.paths.assetsRoot / "textures" / "blocks");
    m_tools.push_back(std::make_unique<StampTool>(*m_content));
    m_tools.push_back(std::make_unique<ModelTool>());
    m_tools.push_back(std::make_unique<AnimTool>());
    m_tools.push_back(std::make_unique<VfxTool>());
    m_tools.push_back(std::make_unique<TownTool>(*m_content));
    m_tools.push_back(std::make_unique<QuestTool>(*m_content, m_assets.paths));
    {
        auto tables = std::make_unique<TableTool>(*m_content, m_assets.paths);
        tables->setVfs(&m_assets.vfs); // Stage 15: dungeon and rare checks
        m_tools.push_back(std::move(tables));
    }
    m_tools.push_back(std::make_unique<UiTool>(m_assets));
    m_tools.push_back(std::make_unique<MarketTool>(*m_content)); // Stage 13 milestone 12
    m_tools.push_back(std::make_unique<VendorTool>(*m_content, m_assets));
    m_tools.push_back(std::make_unique<ClassesTool>(*m_content, m_assets)); // Stage 14 milestone 11
    m_tools.push_back(std::make_unique<AchievementTool>(*m_content, m_assets)); // Stage 15 milestone 12
    m_tools[0]->newDocument();
    return true;
}

bool EditorApp::initWindow()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
    {
        BQ_LOG_ERROR("editor", "SDL_Init failed: {}", SDL_GetError());
        return false;
    }
    m_sdlReady = true;
    m_window = SDL_CreateWindow("BlockQuest Editor", m_cli.getIntOr("width", 1600), m_cli.getIntOr("height", 900),
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (m_cli.has("hidden") ? SDL_WINDOW_HIDDEN : 0));
    if (!m_window)
    {
        BQ_LOG_ERROR("editor", "SDL_CreateWindow failed: {}", SDL_GetError());
        return false;
    }
#if defined(BQ_DEBUG)
    const bool gpuDebug = !m_cli.has("no-gpu-debug");
#else
    const bool gpuDebug = m_cli.has("gpu-debug");
#endif
    if (!m_renderer.init(m_window, m_assets.vfs, m_cli.getOr("gpu-driver", ""), gpuDebug, m_content->blockRegistry, true)) return false;
    m_renderer.loadColorGrade(m_assets.vfs); // the same grade as the game
    std::string err;
    if (auto atlas = buildBlockAtlas(m_assets.vfs, m_renderer.maxTextureSize(), &err))
    {
        std::vector<std::string> warnings;
        m_renderer.setAtlas(*atlas, buildAtlasLookup(m_content->blocks, *atlas, &warnings));
    }
    else BQ_LOG_WARN("editor", "block atlas failed: {}", err);

    const auto dir = m_assets.paths.cacheRoot / "editor";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    m_iniPath = (dir / "imgui.ini").string();
    // --no-save-layout (screenshots, smoke tests): the default layout, and neither imgui.ini nor
    // the recent-files list is read or written.
    if (!client::imguiInit(m_window, m_renderer, m_cli.has("no-save-layout") ? nullptr : m_iniPath.c_str(), true)) return false;
    m_imguiReady = true;
    loadRecent();
    SDL_SetWindowTitle(m_window, std::format("BlockQuest Editor [{}]", m_renderer.driverName()).c_str());
    BQ_LOG_INFO("editor", "ready: assets at {}", m_assets.paths.assetsRoot.string());
    return true;
}

void EditorApp::shutdown()
{
    if (m_imguiReady)
    {
        client::imguiShutdown(m_renderer);
        m_imguiReady = false;
    }
    m_renderer.shutdown();
    if (m_window)
    {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
    if (m_sdlReady)
    {
        SDL_Quit();
        m_sdlReady = false;
    }
}

// ---- input -------------------------------------------------------------------------------------

void EditorApp::handleEvent(const SDL_Event& ev)
{
    client::imguiProcessEvent(ev);
    const ImGuiIO& io = ImGui::GetIO();
    switch (ev.type)
    {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: requestQuit(); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.button == SDL_BUTTON_LEFT && !imguiOwnsMouse()) m_mouseLeftClicked = true;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (!imguiOwnsMouse() && !tool().handlesCamera()) m_camera.zoom(ev.wheel.y);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (!imguiOwnsMouse() && !m_gizmo.dragging() && !tool().handlesCamera())
            {
                const SDL_MouseButtonFlags b = ev.motion.state;
                const float h = std::max(1.0f, io.DisplaySize.y);
                if ((b & SDL_BUTTON_RMASK) || ((b & SDL_BUTTON_LMASK) && (SDL_GetModState() & SDL_KMOD_ALT)))
                    m_camera.orbit(ev.motion.xrel * 0.008f, -ev.motion.yrel * 0.008f);
                else if (b & SDL_BUTTON_MMASK) m_camera.pan(ev.motion.xrel / h, ev.motion.yrel / h);
            }
            break;
        case SDL_EVENT_KEY_DOWN:
        {
            if (io.WantTextInput) break;
            const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0, shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
            const SDL_Keycode k = ev.key.key;
            if (ctrl && k == SDLK_N) openNewDialog();
            else if (ctrl && k == SDLK_S) save(shift);
            else if (ctrl && k == SDLK_Z && !shift) tool().undo();
            else if (ctrl && (k == SDLK_Y || (k == SDLK_Z && shift))) tool().redo();
            else if (!ctrl && k == SDLK_F)
            {
                if (!tool().handlesCamera()) tool().frameCamera(m_camera);
            }
            else if (!ctrl && !(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK))
            {
                if (k == SDLK_Q) m_gizmo.mode = GizmoMode::Select;
                else if (k == SDLK_W) m_gizmo.mode = GizmoMode::Move;
                else if (k == SDLK_E) m_gizmo.mode = GizmoMode::Rotate;
                else if (k == SDLK_R) m_gizmo.mode = GizmoMode::Scale;
                else if (k == SDLK_B) m_gizmo.mode = GizmoMode::Bounds;
                else if (k == SDLK_X) m_gizmo.localAxes = !m_gizmo.localAxes;
            }
            break;
        }
        default: break;
    }
}

void EditorApp::cameraInput(float dt)
{
    // Hold the right button and use WASD / Q E to fly, Shift to go faster.
    if (!(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK) || ImGui::GetIO().WantTextInput) return;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    glm::vec3 m(0.0f);
    if (keys[SDL_SCANCODE_W]) m.z += 1.0f;
    if (keys[SDL_SCANCODE_S]) m.z -= 1.0f;
    if (keys[SDL_SCANCODE_D]) m.x += 1.0f;
    if (keys[SDL_SCANCODE_A]) m.x -= 1.0f;
    if (keys[SDL_SCANCODE_E]) m.y += 1.0f;
    if (keys[SDL_SCANCODE_Q]) m.y -= 1.0f;
    if (m == glm::vec3(0.0f)) return;
    const float speed = std::max(2.0f, m_camera.distance) * (keys[SDL_SCANCODE_LSHIFT] ? 3.0f : 1.0f);
    m_camera.fly(glm::normalize(m) * speed * dt);
}

// ---- frame -------------------------------------------------------------------------------------

client::FrameView EditorApp::buildFrameView(glm::vec2 size)
{
    client::FrameView v;
    const float aspect = size.y > 0.0f ? size.x / size.y : 16.0f / 9.0f;
    v.viewProj = m_camera.viewProj(aspect);
    const glm::vec3 fwd = m_camera.forward();
    v.skyInvViewProj = glm::inverse(m_camera.projection(aspect) * glm::lookAtRH(glm::vec3(0.0f), fwd, glm::vec3(0, 1, 0)));
    v.cameraPos = m_camera.eye();
    v.sunDir = glm::normalize(glm::vec3(0.45f, 0.8f, 0.35f));
    v.sunIntensity = 1.23f; // the game's noon sun is 1.12; a little brighter to read shapes
    v.fogStart = 600.0f;
    v.fogEnd = 1500.0f;
    v.time = static_cast<float>(SDL_GetTicks()) * 0.001f;
    return v;
}

void EditorApp::drawGrid(const glm::mat4& viewProj, glm::vec2 size)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    constexpr int kHalf = 16;
    for (int i = -kHalf; i <= kHalf; ++i)
    {
        const float f = static_cast<float>(i);
        const ImU32 col = i == 0 ? IM_COL32(255, 255, 255, 70) : (i % 4 == 0 ? IM_COL32(255, 255, 255, 45) : IM_COL32(255, 255, 255, 22));
        glm::vec2 a, b;
        if (client::projectSegment(viewProj, {f, 0, -kHalf}, {f, 0, kHalf}, size, a, b)) dl->AddLine(iv(a), iv(b), col);
        if (client::projectSegment(viewProj, {-kHalf, 0, f}, {kHalf, 0, f}, size, a, b)) dl->AddLine(iv(a), iv(b), col);
    }
    // Axes: +x red, +y green, +z blue.
    const std::pair<glm::vec3, ImU32> axes[] = {{{1, 0, 0}, IM_COL32(230, 70, 70, 200)}, {{0, 1, 0}, IM_COL32(90, 210, 90, 200)}, {{0, 0, 1}, IM_COL32(80, 130, 240, 200)}};
    for (const auto& [d, col] : axes)
    {
        glm::vec2 a, b;
        if (client::projectSegment(viewProj, glm::vec3(0.0f), d * 2.0f, size, a, b)) dl->AddLine(iv(a), iv(b), col, 2.0f);
    }
}

// A panel with no saved settings (new since the layout was saved) is docked beside an older one,
// instead of floating over the view.
void EditorApp::dockNewWindows(unsigned dockspace)
{
    static const std::pair<const char*, const char*> kBeside[] = {{"Effects", "Outliner"}, {"Effect", "Node"}, {"Emitter", "Key"}, {"Preview", "Timeline"},
        {"Town layout", "Outliner"}, {"Town type", "Node"}, {"UI screens", "Files"}, {"UI tree", "Outliner"}, {"UI node", "Node"},
        {"UI theme", "Region"}, {"Block properties", "Stamp"}, {"Quest list", "Outliner"}, {"Quest", "Node"}, {"Quest problems###QuestProblems", "Region"}, {"Quest chains", "Region"},
        {"Table rows", "Outliner"}, {"Table entry", "Node"}, {"Table problems###TableProblems", "Region"}, {"Outfits", "Model"},
        {"Basket", "Outliner"}, {"Basket entry", "Node"}, {"Market problems", "Region"}, {"Vendor list", "Outliner"}, {"Trade terms", "Node"},
        {"Vendor problems", "Region"}};
    for (const auto& [window, beside] : kBeside)
    {
        if (ImGui::FindWindowSettingsByID(ImHashStr(window))) continue;
        const ImGuiWindowSettings* s = ImGui::FindWindowSettingsByID(ImHashStr(beside));
        if (s && s->DockId) ImGui::DockBuilderDockWindow(window, s->DockId);
    }
    // The Town tab's map is 2D: it takes the middle (the 3D view, which that tab doesn't use).
    if (!ImGui::FindWindowSettingsByID(ImHashStr("Town map")))
        if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace)) ImGui::DockBuilderDockWindow("Town map", central->ID);
    if (!ImGui::FindWindowSettingsByID(ImHashStr("Quest preview")))
        if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace)) ImGui::DockBuilderDockWindow("Quest preview", central->ID);
    if (!ImGui::FindWindowSettingsByID(ImHashStr("Table preview")))
        if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace)) ImGui::DockBuilderDockWindow("Table preview", central->ID);
}

// Files and the tool palettes on the left, properties on the right, the viewport in between.
// Built on first run (no saved docking) and by View > Reset layout.
void EditorApp::defaultLayout(unsigned dockspace, bool force)
{
    ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspace);
    if (!node || (!force && (!node->IsLeafNode() || node->Windows.Size > 0))) return;
    const ImVec2 size = ImGui::GetMainViewport()->WorkSize;
    ImGui::DockBuilderRemoveNodeChildNodes(dockspace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID centre = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, 0.22f, nullptr, &centre);
    const ImGuiID right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.28f, nullptr, &centre);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.3f, nullptr, &centre);
    ImGuiID leftBottom = 0, rightBottom = 0;
    const ImGuiID leftTop = ImGui::DockBuilderSplitNode(left, ImGuiDir_Up, 0.3f, nullptr, &leftBottom);
    const ImGuiID rightTop = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.55f, nullptr, &rightBottom);
    ImGui::DockBuilderDockWindow("Files", leftTop);
    ImGui::DockBuilderDockWindow("UI screens", leftTop);
    for (const char* w : {"Stamp Tools", "Blocks", "Outliner", "Effects", "Town layout", "UI tree", "Quest list", "Table rows", "Basket", "Vendor list"})
        ImGui::DockBuilderDockWindow(w, leftBottom);
    for (const char* w : {"Timeline", "Preview"}) ImGui::DockBuilderDockWindow(w, bottom);
    for (const char* w : {"Stamp", "Block properties", "Node", "Clip", "Effect", "Town type", "UI node", "Quest", "Table entry", "Basket entry", "Trade terms"})
        ImGui::DockBuilderDockWindow(w, rightTop);
    ImGui::DockBuilderDockWindow("Town map", centre);
    ImGui::DockBuilderDockWindow("Quest preview", centre);
    ImGui::DockBuilderDockWindow("Table preview", centre);
    for (const char* w : {"Region", "Markers", "Zones", "Terrain preview", "Problems###StampProblems", "Sockets", "Node sets", "Model", "Outfits", "Textures",
             "Pixel painter", "Key", "Events", "Emitter", "UI theme", "Quest problems###QuestProblems", "Quest chains", "Table problems###TableProblems",
             "Market problems", "Vendor problems"})
        ImGui::DockBuilderDockWindow(w, rightBottom);
    ImGui::DockBuilderFinish(dockspace);
}

void EditorApp::frame(float dt)
{
    if (tool().usesScene() && !tool().handlesCamera()) cameraInput(dt);
    client::imguiNewFrame();
    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
    if (!m_layoutChecked || m_resetLayout) defaultLayout(dockspace, m_resetLayout);
    m_layoutChecked = true;
    m_resetLayout = false;
    if (!m_newWindowsDocked)
    { // panels added since imgui.ini was saved join the dock node of a panel the layout already has
        m_newWindowsDocked = true;
        dockNewWindows(dockspace);
    }
    // Centre the 3D view in the space the docked panels leave free.
    if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace); central && central->Size.x > 1.0f && central->Size.y > 1.0f)
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const float w = std::max(1.0f, vp->Size.x), h = std::max(1.0f, vp->Size.y);
        const float cx = (central->Pos.x - vp->Pos.x + central->Size.x * 0.5f) / w, cy = (central->Pos.y - vp->Pos.y + central->Size.y * 0.5f) / h;
        m_camera.lens = {cx * 2.0f - 1.0f, 1.0f - cy * 2.0f, central->Size.x / w, central->Size.y / h};
        m_viewRect = {central->Pos.x, central->Pos.y, central->Size.x, central->Size.y};
    }
    const ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 size{io.DisplaySize.x, io.DisplaySize.y};
    client::FrameView view = buildFrameView(size);
    m_gizmo.beginFrame();

    EditorContext ctx;
    ctx.content = &*m_content;
    ctx.assets = &m_assets;
    ctx.renderer = &m_renderer;
    ctx.camera = &m_camera;
    ctx.gizmo = &m_gizmo;
    ctx.textures = &m_textures;
    ctx.viewportMouse = !imguiOwnsMouse();
    ctx.viewRect = m_viewRect;
    ctx.view.viewProj = view.viewProj;
    ctx.view.camera = m_camera;
    ctx.view.size = size;
    ctx.view.rect = m_viewRect;
    ctx.view.mouse = {io.MousePos.x, io.MousePos.y};
    ctx.view.mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left) && (m_gizmo.dragging() || ctx.viewportMouse);
    ctx.view.mouseClicked = m_mouseLeftClicked;
    ctx.view.allowHover = ctx.viewportMouse;
    ctx.status = [this](std::string s)
    { setStatus(std::move(s)); };

    drawMenu();
    if (m_sceneTool != m_active)
    { // another tab takes the 3D view: drop the old tab's chunk meshes
        m_gizmo.cancel();
        m_renderer.clearMeshes();
        tool().sceneReset();
        if (m_sceneTool < m_tools.size() && m_tools[m_sceneTool]->frontView() != tool().frontView())
            m_camera.yaw = tool().frontView() ? glm::pi<float>() - 0.6f : 0.6f; // models face -Z
        m_sceneTool = m_active;
    }
    if (tool().usesScene() && !tool().handlesCamera()) drawGrid(view.viewProj, size);
    tool().drawPanels(ctx);
    tool().drawViewport(ctx);
    if (m_textures.dirty)
    { // painted or new face textures: re-pack and upload
        m_textures.rebuild();
        m_renderer.setModelAtlas(m_textures.atlas);
        m_textures.dirty = false;
    }
    tool().buildScene(ctx, view);
    drawFiles();
    drawStatus();
    drawModals();

    ImGui::Render();
    if (!m_renderer.renderFrame(view, ImGui::GetDrawData(), tool().uiDrawList(), tool().uiAtlas()) &&
        (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED))
        SDL_Delay(16);
}

// ---- menus, files, status ----------------------------------------------------------------------

void EditorApp::drawMenu()
{
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem(std::format("New {}...", tool().newKind()).c_str(), "Ctrl+N")) openNewDialog();
        if (ImGui::MenuItem("Duplicate...", nullptr, false, !tool().path.empty() && !tool().newTemplates(m_assets.paths).empty()))
            openDuplicateDialog(tool().path);
        if (ImGui::MenuItem("New untitled")) guarded([this]
        { newDocument(); });
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A blank document with no file yet (Save asks where)");
        if (ImGui::MenuItem("Save", "Ctrl+S")) save(false);
        if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S")) save(true);
        if (ImGui::BeginMenu("Recent", !m_recent.empty()))
        {
            for (const auto& r : m_recent)
                if (ImGui::MenuItem(r.c_str()))
                {
                    const std::filesystem::path p = r;
                    guarded([this, p]
                    { openFile(p); });
                }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) requestQuit();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit"))
    {
        if (ImGui::MenuItem(tool().canUndo() ? ("Undo " + tool().undoLabel()).c_str() : "Undo", "Ctrl+Z", false, tool().canUndo())) tool().undo();
        if (ImGui::MenuItem(tool().canRedo() ? ("Redo " + tool().redoLabel()).c_str() : "Redo", "Ctrl+Y", false, tool().canRedo())) tool().redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View"))
    {
        if (ImGui::MenuItem("Reset layout")) m_resetLayout = true;
        if (ImGui::MenuItem("Frame", "F")) tool().frameCamera(m_camera);
        if (ImGui::MenuItem("Select tool", "Q", m_gizmo.mode == GizmoMode::Select)) m_gizmo.mode = GizmoMode::Select;
        if (ImGui::MenuItem("Translate gizmo", "W", m_gizmo.mode == GizmoMode::Move)) m_gizmo.mode = GizmoMode::Move;
        if (ImGui::MenuItem("Rotate gizmo", "E", m_gizmo.mode == GizmoMode::Rotate)) m_gizmo.mode = GizmoMode::Rotate;
        if (ImGui::MenuItem("Scale gizmo", "R", m_gizmo.mode == GizmoMode::Scale)) m_gizmo.mode = GizmoMode::Scale;
        if (ImGui::MenuItem("Bounds gizmo", "B", m_gizmo.mode == GizmoMode::Bounds)) m_gizmo.mode = GizmoMode::Bounds;
        ImGui::Separator();
        ImGui::MenuItem("Local axes", "X", &m_gizmo.localAxes);
        ImGui::MenuItem("Snap gizmo", nullptr, &m_gizmo.snapEnabled);
        ImGui::EndMenu();
    }
#if defined(_DEBUG)
    if (ImGui::BeginMenu("Programmer"))
    {
        if (ImGui::MenuItem("Item Picker"))
            ImGui::DebugStartItemPicker();

        ImGui::EndMenu();
    }
#endif // debug
    ImGui::Separator();
    if (ImGui::BeginTabBar("##tools"))
    {
        // Opening a file of another kind switches tabs: select it in the bar for one frame.
        const bool switching = m_active != m_tabShown;
        for (size_t i = 0; i < m_tools.size(); ++i)
        {
            const std::string label = std::format("{}{}###tool{}", m_tools[i]->name(), m_tools[i]->dirty() ? " *" : "", i);
            const ImGuiTabItemFlags flags = switching && i == m_active ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(label.c_str(), nullptr, flags))
            {
                if (!switching) m_active = i;
                ImGui::EndTabItem();
            }
        }
        m_tabShown = m_active;
        ImGui::EndTabBar();
    }
    const std::string file = tool().path.empty() ? std::string("untitled") : tool().path.filename().string();
    ImGui::TextDisabled("  %s%s", file.c_str(), tool().dirty() ? " (modified)" : "");
    ImGui::EndMainMenuBar();
}

void EditorApp::drawFiles()
{
    if (!ImGui::Begin("Files"))
    {
        ImGui::End();
        return;
    }

    if (ImGui::Button(std::format("New {}...", tool().newKind()).c_str()))
        openNewDialog();
    ImGui::SameLine();
    static char filter[64] = {};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "filter", filter, sizeof(filter));

    auto size = ImGui::GetContentRegionAvail();
    size.y -= ImGui::GetFrameHeightWithSpacing() * 1.0f;

    if (ImGui::BeginChild("FileFrame", size))
    {
        const auto root = tool().folder(m_assets.paths);
        const std::string ext = tool().extension();
        std::error_code ec;
        const auto files = listFiles(root, ext);
        const std::string f = lower(filter);
        for (const auto& p : files)
        {
            const std::string rel = std::filesystem::relative(p, root, ec).generic_string();
            if (!f.empty() && lower(rel).find(f) == std::string::npos) continue;
            if (ImGui::Selectable(rel.c_str(), p == tool().path, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                guarded([this, p]
                { openFile(p); });
            if (ImGui::BeginPopupContextItem())
            {
                if (ImGui::MenuItem("Open"))
                    guarded([this, p]
                    { openFile(p); });
                const auto templates = tool().newTemplates(m_assets.paths);
                const bool canDup = std::find(templates.begin(), templates.end(), p) != templates.end();
                if (ImGui::MenuItem("Duplicate...", nullptr, false, canDup))
                    openDuplicateDialog(p);
                ImGui::EndPopup();
            }
        }
        if (files.empty()) ImGui::TextDisabled("No %s files under %s", ext.c_str(), root.generic_string().c_str());
    }
    ImGui::EndChild();

    ImGui::TextDisabled("Double-click to open, right-click for options.");
    ImGui::End();
}

void EditorApp::drawStatus()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float h = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - h));
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, h));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 2));
    if (ImGui::Begin("##status", nullptr, flags))
    {
        ImGui::TextUnformatted(m_status.c_str());
        ImGui::SameLine(std::max(200.0f, vp->Size.x - 540.0f));
        ImGui::TextDisabled("RMB orbit  MMB pan  wheel zoom  RMB+WASD fly  F frame  Q/W/E/R/B tool");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void EditorApp::drawModals()
{
    if (m_askUnsaved)
    {
        ImGui::OpenPopup("Unsaved changes");
        m_askUnsaved = false;
    }
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("The %s tab has unsaved changes.", tool().name());
        if (ImGui::Button("Save"))
        {
            ImGui::CloseCurrentPopup();
            if (save(false) && m_pending) std::exchange(m_pending, nullptr)();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard"))
        {
            ImGui::CloseCurrentPopup();
            if (m_pending) std::exchange(m_pending, nullptr)();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
            m_pending = nullptr;
        }
        ImGui::EndPopup();
    }

    if (m_askSaveAs)
    {
        ImGui::OpenPopup("Save as");
        m_askSaveAs = false;
    }
    if (ImGui::BeginPopupModal("Save as", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        const auto root = tool().folder(m_assets.paths);
        ImGui::Text("Path under %s", root.generic_string().c_str());
        ImGui::SetNextItemWidth(420.0f);
        const bool enter = ImGui::InputText("##name", m_saveAsName, sizeof(m_saveAsName), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Save") || enter)
        {
            std::string name = m_saveAsName;
            if (!name.ends_with(tool().extension())) name += tool().extension();
            const auto file = root / name;
            if (auto err = tool().saveFile(file); err.empty())
            {
                addRecent(file);
                setStatus("Saved " + file.generic_string());
                ImGui::CloseCurrentPopup();
                if (m_pending) std::exchange(m_pending, nullptr)();
            }
            else setStatus("Save failed: " + err);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
            m_pending = nullptr;
        }
        ImGui::EndPopup();
    }

    if (m_askNew)
    {
        ImGui::OpenPopup("New file");
        m_askNew = false;
    }
    if (ImGui::BeginPopupModal("New file", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        const auto& paths = m_assets.paths;
        ImGui::Text(m_newIsDuplicate ? "Duplicate %s" : "New %s", tool().newKind());
        ImGui::SetNextItemWidth(420.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("Name", m_newName, sizeof(m_newName), ImGuiInputTextFlags_EnterReturnsTrue);
        if (!m_newTemplates.empty())
        {
            std::error_code ec;
            const auto root = tool().folder(paths);
            auto relName = [&](int i)
            { return std::filesystem::relative(m_newTemplates[static_cast<size_t>(i)], root, ec).generic_string(); };
            ImGui::SetNextItemWidth(420.0f);
            if (ImGui::BeginCombo("Start from", m_newFrom < 0 ? "(blank)" : relName(m_newFrom).c_str()))
            {
                if (ImGui::Selectable("(blank)", m_newFrom < 0)) m_newFrom = -1;
                for (int i = 0; i < static_cast<int>(m_newTemplates.size()); ++i)
                    if (ImGui::Selectable(relName(i).c_str(), i == m_newFrom)) m_newFrom = i;
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Blank, or a copy of an existing file renamed to the new name");
        }
        const std::string name = m_newName;
        const bool valid = validNewName(name);
        const auto file = valid ? tool().newFilePath(paths, name) : std::filesystem::path();
        std::error_code ec;
        const bool exists = valid && std::filesystem::exists(file, ec);
        if (!valid) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Use letters, digits, _ and - (and / for a subfolder)");
        else if (exists) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s already exists", std::filesystem::relative(file, paths.assetsRoot, ec).generic_string().c_str());
        else ImGui::TextDisabled("Creates assets/%s", std::filesystem::relative(file, paths.assetsRoot, ec).generic_string().c_str());
        ImGui::BeginDisabled(!valid || exists);
        const bool create = ImGui::Button(m_newIsDuplicate ? "Duplicate & Edit" : "Create") || (enter && valid && !exists);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        if (create)
        {
            ImGui::CloseCurrentPopup();
            const std::filesystem::path from = m_newFrom < 0 ? std::filesystem::path() : m_newTemplates[static_cast<size_t>(m_newFrom)];
            auto action = [this, file, from]
            { createFile(file, from); };
            if (tool().newKeepsDocument()) action();
            else guarded(std::move(action));
        }
        ImGui::EndPopup();
    }
}

// ---- document actions --------------------------------------------------------------------------

void EditorApp::guarded(std::function<void()> action)
{
    if (!tool().dirty())
    {
        action();
        return;
    }
    m_pending = std::move(action);
    m_askUnsaved = true;
}

void EditorApp::newDocument()
{
    tool().newDocument();
    tool().path.clear();
    setStatus(std::format("New {}", tool().name()));
}

void EditorApp::openNewDialog()
{
    // A free default name: new_<kind>, new_<kind>_2, ...
    std::string base = std::string("new_") + tool().newKind();
    std::replace(base.begin(), base.end(), ' ', '_');
    std::string name = base;
    std::error_code ec;
    for (int i = 2; std::filesystem::exists(tool().newFilePath(m_assets.paths, name), ec); ++i) name = std::format("{}_{}", base, i);
    std::snprintf(m_newName, sizeof(m_newName), "%s", name.c_str());
    m_newTemplates = tool().newTemplates(m_assets.paths);
    m_newFrom = -1;
    m_newIsDuplicate = false;
    m_askNew = true;
}

void EditorApp::openDuplicateDialog(const std::filesystem::path& source)
{
    m_newTemplates = tool().newTemplates(m_assets.paths);
    m_newFrom = -1;
    for (int i = 0; i < static_cast<int>(m_newTemplates.size()); ++i)
    {
        if (m_newTemplates[static_cast<size_t>(i)] == source)
        {
            m_newFrom = i;
            break;
        }
    }
    if (m_newFrom < 0)
    {
        setStatus("Cannot duplicate " + source.filename().string());
        return;
    }

    std::error_code ec;
    const auto root = tool().folder(m_assets.paths);
    const std::string ext = tool().extension();
    std::string relNoExt = std::filesystem::relative(source, root, ec).generic_string();
    if (!ec && relNoExt.ends_with(ext) && relNoExt.size() > ext.size()) relNoExt.resize(relNoExt.size() - ext.size());
    else relNoExt.clear();

    std::string base = (!relNoExt.empty() && validNewName(relNoExt) && tool().newFilePath(m_assets.paths, relNoExt) == source) ? relNoExt : baseName(source, ext);
    if (!validNewName(base))
    {
        base = std::string("new_") + tool().newKind();
        std::replace(base.begin(), base.end(), ' ', '_');
    }
    base += "_copy";

    std::string name = base;
    for (int i = 2; std::filesystem::exists(tool().newFilePath(m_assets.paths, name), ec); ++i)
        name = std::format("{}_{}", base, i);
    std::snprintf(m_newName, sizeof(m_newName), "%s", name.c_str());
    m_newIsDuplicate = true;
    m_askNew = true;
}

void EditorApp::createFile(const std::filesystem::path& file, const std::filesystem::path& from)
{
    if (auto err = tool().createFile(file, from); !err.empty())
    {
        setStatus("New failed: " + err);
        return;
    }
    addRecent(file);
    frameOpened();
    setStatus("Created " + file.generic_string() + (from.empty() ? "" : " from " + from.filename().string()));
}

void EditorApp::frameOpened()
{
    if (tool().frontView()) m_camera.yaw = glm::pi<float>() - 0.6f; // three-quarter front
    tool().frameCamera(m_camera);
}

void EditorApp::openFile(const std::filesystem::path& file)
{
    // Pick the tab from the extension.
    const std::string name = file.filename().string();
    // The longest matching extension wins: "x.stamp.json" is a stamp, "fire.json" an effect file;
    // between equal ones, the tab whose folder holds the file (data/quests/*.json is a quest file).
    size_t best = 0;
    bool bestInFolder = false;
    size_t bestFolderLen = 0;
    for (size_t i = 0; i < m_tools.size(); ++i)
    {
        const std::string ext = m_tools[i]->extension();
        if (!name.ends_with(ext)) continue;
        std::error_code ec;
        const auto toolFolder = m_tools[i]->folder(m_assets.paths);
        const auto rel = std::filesystem::relative(std::filesystem::absolute(file, ec), toolFolder, ec).generic_string();
        const bool inFolder = !ec && !rel.empty() && !rel.starts_with("..");
        const size_t folderLen = toolFolder.generic_string().size();
        if (ext.size() > best || (ext.size() == best && inFolder && (!bestInFolder || folderLen > bestFolderLen)))
        {
            m_active = i;
            best = ext.size();
            bestInFolder = inFolder;
            bestFolderLen = folderLen;
        }
    }
    if (auto err = tool().openFile(file); !err.empty())
    {
        setStatus("Open failed: " + err);
        BQ_LOG_WARN("editor", "open {}: {}", file.string(), err);
        return;
    }
    addRecent(file);
    frameOpened();
    setStatus("Opened " + file.generic_string());
}

bool EditorApp::save(bool saveAs)
{
    if (saveAs || tool().path.empty())
    {
        const auto root = tool().folder(m_assets.paths);
        const auto suggested = tool().path.empty() ? tool().suggestedPath(m_assets.paths) : tool().path;
        std::error_code ec;
        const std::string rel = std::filesystem::relative(suggested, root, ec).generic_string();
        std::snprintf(m_saveAsName, sizeof(m_saveAsName), "%s", rel.c_str());
        m_askSaveAs = true;
        return false; // finishes in the Save as dialog
    }
    if (auto err = tool().saveFile(tool().path); !err.empty())
    {
        setStatus("Save failed: " + err);
        return false;
    }
    setStatus("Saved " + tool().path.generic_string());
    return true;
}

void EditorApp::requestQuit()
{
    // Ask about each dirty tab in turn.
    for (size_t i = 0; i < m_tools.size(); ++i)
        if (m_tools[i]->dirty())
        {
            m_active = i;
            m_askUnsaved = true;
            // Saved or discarded: this tab is clean (discarding reloads it), then ask about the next.
            m_pending = [this, i]
            {
                if (m_tools[i]->dirty())
                {
                    if (m_tools[i]->path.empty()) m_tools[i]->newDocument();
                    else m_tools[i]->openFile(m_tools[i]->path);
                }
                requestQuit();
            };
            return;
        }
    m_running = false;
}

void EditorApp::setStatus(std::string s)
{
    BQ_LOG_INFO("editor", "{}", s);
    m_status = std::move(s);
}

void EditorApp::addRecent(const std::filesystem::path& file)
{
    const std::string s = file.generic_string();
    std::erase(m_recent, s);
    m_recent.insert(m_recent.begin(), s);
    if (m_recent.size() > kMaxRecent) m_recent.resize(kMaxRecent);
    if (!m_cli.has("no-save-layout")) saveRecent();
}

void EditorApp::loadRecent()
{
    std::ifstream in(m_assets.paths.cacheRoot / "editor" / "recent.txt");
    for (std::string line; std::getline(in, line);)
        if (!line.empty() && m_recent.size() < kMaxRecent) m_recent.push_back(line);
}

void EditorApp::saveRecent() const
{
    std::string text;
    for (const auto& r : m_recent) text += r + "\n";
    writeFileAtomic(m_assets.paths.cacheRoot / "editor" / "recent.txt", text);
}

} // namespace bq::editor
