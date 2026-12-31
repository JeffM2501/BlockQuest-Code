#pragma once
#include "DiscordPresence.h"
#include "StartupFlow.h"
#include "audio/AudioDevice.h"
#include "bq/audio/AudioEngine.h"
#include "bq/vfx/ParticleSystem.h"
#include "bq/core/CommandLine.h"
#include "bq/core/DayClock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/game/Settings.h"
#include "bq/items/Inventory.h"
#include "bq/model/AvatarAnim.h"
#include "bq/model/ModelDraw.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/CombatMessages.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/MapMessages.h"
#include "bq/net/FactionMessages.h"
#include "bq/net/SkillMessages.h"
#include "bq/net/QuestMessages.h"
#include "bq/net/RealmGate.h"
#include "bq/net/SocialMessages.h"
#include "bq/physics/CharacterController.h"
#include "bq/render/AtlasPacker.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/Interpolation.h"
#include "bq/sim/Prediction.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfs/FileWatcher.h"
#include "bq/worldgen/StampPlacer.h"
#include "bq/ui/Minimap.h"
#include "bq/ui/WorldMapTiles.h"
#include "bq/ui/Ui.h"
#include "gpu/Renderer.h"
#include "gpu/VideoMemory.h"
#include "gpu/WorldMarks.h"
#include "world/ClientWorld.h"

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>

struct SDL_Window;
union SDL_Event;

namespace bq::script
{
class ScriptHost;
}

namespace bq::client
{

class ClientApp
{
public:
    // `crashFolder`: where crash reports are kept (vfs::startAppLogs), empty without one.
    explicit ClientApp(CommandLine cli, std::filesystem::path crashFolder = {})
        : m_cli(std::move(cli)), m_crashFolder(std::move(crashFolder)) {}
    int run();

private:
    bool init();
    void shutdown();
    // autoCharacter: in a server's character lobby, play (or make) m_playerName without asking.
    // The startup screens (Stage 16 milestone 4) drive the lobby themselves.
    void connect(bool autoCharacter = true);
    std::array<u8, net::kAccountKeySize> accountKeyFor(const std::string& host, u16 port);
    std::filesystem::path accountKeyFile(const std::string& host, u16 port) const;
    void startWorld(u64 seed);
    void spawnAt(float x, float z);
    void teleportToPoi(int direction);

    void handleEvent(const SDL_Event& ev, bool& running);
    // MMO-style mouse: the cursor is free for the UI. Holding a mouse button in the world hides it
    // and turns the view: left button orbits the camera alone, right button steers the character
    // (it turns to face the camera), both buttons run forward. setMouseLook(false) ends both.
    // Keys reach the game unless an ImGui text field has focus.
    void setMouseLook(bool on);
    bool gameKeysEnabled() const;
    bool keyDown(KeyAction a) const;                // held now, on either of its keys
    bool onKeyPressed(u16 key, u8 mods);            // runs the action the player gave that key; false: none
    bool runKeyAction(KeyAction a, u16 key);        // key: the one pressed, 0 for a button on the screen
    struct MoveKeys { float fwd = 0.0f, side = 0.0f; bool jump = false, flyDown = false, sprint = false, block = false; };
    // Once per frame: movement keys, A/D turning (strafing while the right button is held), and the
    // camera swinging back behind the character when it moves.
    MoveKeys readMoveKeys(float dt);
    void updatePlayer(float dt);
    void updateBench(float dt);
    FrameView buildFrameView(float time);
    std::vector<GpuPointLight> gatherLights(const glm::vec3& eye, float time) const;
    void drawOverlay(float frameMs);     // F1 stats strip (and calls drawDebugWindow)
    void drawDebugWindow(float frameMs); // F3: every debug readout, option and Dev command
    void finishBench();
    DiscordActivity buildDiscordActivity() const;

    // Camera (rendering only: the simulated character is never changed here).
    // eyePosition is the player's head (smoothed over steps); cameraPosition is where the view is
    // rendered from (the head in first person, behind the shoulder in third person, V / F5).
    glm::vec3 rawFeet() const;
    glm::vec3 eyePosition() const;
    glm::vec3 cameraPosition() const;
    glm::vec3 viewForward() const;
    float cameraYaw() const { return m_yaw + m_camYawOffset; }
    // Window point targeting casts through: the cursor in third person (where it was pressed while
    // looking), the screen centre in first person.
    glm::vec2 targetScreenPoint() const;
    void noteStep(const CharacterState& before, const CharacterState& after);
    void updateCamera(float dt);
    // Block under targetScreenPoint, cast from the camera; only blocks the server would accept
    // (within `reach` of the player's head) count.
    std::optional<RayHit> targetRay(float reach) const;
    // World-space direction of the ray through targetScreenPoint (cursor / crosshair).
    glm::vec3 aimDirection() const;

    // Online session (ClientNet.cpp).
    bool online() const;
    void beginOnlineSession();
    void endOnlineSession();
    void handleNetMessages(double now);
    void updateOnlinePlayer(float dt, double now);
    void buildAvatars(FrameView& view, double now);
    // Gather nodes' models (ore pieces) on their open faces, after the avatars (ClientNodes.cpp).
    void addNodeModels(FrameView& view);
    void refreshNearbyStamps(const glm::vec3& eye);
    // The gather node being harvested jiggles with each hit (ClientNodes.cpp): sets view.jiggle*.
    void setNodeJiggle(FrameView& view, double t) const;
    void drawNameTags(const FrameView& view);
    // Gear boxes from replicated appearance data (Stage 3) and glowing players as point lights.
    // `modeledToo` = false skips parts drawn as models (Stage 7).
    void appendGearBoxes(std::vector<AvatarInstance>& out, const glm::vec3& pos, float yaw, const net::EntityAppearance& look,
        bool modeledToo = true) const;
    // Stage 7 models (ClientModels.cpp): avatars, creatures and gear drawn as animated models.
    struct EntityAnim
    {
        model::AvatarAnimator anim;
        u32 generation = 0;   // the model library's generation the animator was set up for
        std::string modelId;
        glm::vec3 lastPos{0.0f};
        double lastTime = -1.0, lastHit = 0.0, seen = 0.0;
        float speed = 0.0f, climb = 0.0f, climbSide = 0.0f;
        bool wasClimbing = false;
        u8 lastClimbDir = 0;
        float climbYaw = 0.0f;
        bool seated = false; // Stage 15: playing the rider's loop
    };
    void initModels();
    void pollModels(double now);
    // The animation state of an entity (0 = our own body), set up for `modelId`; null without a model.
    // Keys: the entity's id; kMountAnimKey | id for the mount under a rider (Stage 15).
    static constexpr u32 kMountAnimKey = 0x10000u;
    EntityAnim* entityAnim(u32 key, const std::string& modelId, const std::vector<std::string>& clips);
    // Speed, climb and the hit flash, then the animator. `onGround` < 0 = unknown (use the climb).
    void animate(EntityAnim& ea, net::NetId id, const glm::vec3& pos, u8 state, int onGround, float windup, double now, float distance,
        bool climbing = false, u8 climbDir = 0, bool seated = false, bool looting = false); // seated (Stage 15): a rider, still on its mount
    // Stage 15: the riding status of an entity's appearance (0 = on foot), and its mount look.
    const MountLook* mountLookOf(net::NetId id) const;
    // Stage 15: a rider sits (riding_loop, else sitting_idle_loop until the art agent's clip comes).
    void seatRider(EntityAnim& ea, bool riding);
    // A model with gear on its sockets; false when the instance budget is full.
    bool appendModelAvatar(EntityAnim& ea, const glm::mat4& world, const std::array<u32, model::kMaterialSlotCount>& slots,
        const net::EntityAppearance* look, u32 tint, std::span<const u8> only = {}, const model::CharacterLook* charLook = nullptr);
    void resolveCompositeOverrides(const model::CharacterLook& look, std::vector<model::FaceOverride>& out);
    void applyLocalLook(const model::CharacterLook& look);
    void appendFirstPerson(FrameView& view);
    // A cast / attack seen on the wire starts the matching clip on the caster.
    void animateCast(const net::CastEvent& e, const AbilityDef* a);
    // Plays a one-shot crafting clip on our own body (first- and third-person).
    void animateCraft(std::string_view clipName);
    // Keeps our own body's looping gather clip in sync with m_game.gather.
    void updateSelfGatherAnim(EntityAnim& ea);
    // A slot picture drawn from the parts' models, in their materials: the UI image's name, or
    // "" when no part has a model (the slot shows its glyph).
    std::string modelIcon(const std::string& key, std::span<const std::pair<const PartDef*, const MaterialDef*>> parts);
    // The player model's head wearing `look`, drawn on the CPU for the Character window's live
    // preview: the UI image name, or "" when there is nothing to draw (ClientModels.cpp).
    std::string lookPortrait(const model::CharacterLook& look);
    // The whole player model wearing `look` and `gear`'s parts (Stage 16: the character select
    // and create screens), drawn into the UI image `image`: its name, or "" when nothing draws.
    std::string figurePortrait(const std::string& image, const model::CharacterLook& look, const net::EntityAppearance* gear);
    std::unordered_map<std::string, u64> m_figureKeys; // what each figure image holds
    // The look editor's rows, into `look` (the character window and the create screen); `set`
    // gets each change (ui/CharacterUi.cpp).
    void buildLookEditor(ui::Node& look, const model::CharacterLook& cur, std::function<void(const model::CharacterLook&)> set);
    // A slot picture loaded from assets:/textures/items/<id>.png (optionally multiplied by `tint`),
    // cached in the UI atlas, or "" when no PNG exists (the slot falls back to its glyph).
    std::string itemIcon(const std::string& id, u32 tint = 0xFFFFFFFFu);
    void addPlayerLights(std::vector<GpuPointLight>& lights, const glm::vec3& eye) const;
    void drawNetworkPanel();
    // Block textures: pack assets:/textures/blocks into the atlas; on reload re-read the block
    // definitions' `textures` maps too (Dev hot reload, no remeshing).
    void rebuildAtlas(bool initial);
    // Stage 3 gameplay (ClientGameplay.cpp): inventory / stats mirror, actions, interaction.
    void initGameplayClient();
    bool handleGameplayMessage(net::MessageType type, const net::Packet& p);
    u32 sendAction(net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {});
    void toast(std::string text, bool error = false);
    void drawGameplayHud(const FrameView& view);
    void updateInteraction(double now);
    void onGameplayKeyUp(u16 key);
    void onGameplayMouse(int button);
    std::vector<std::string> describeSlot(const SlotContent& c);
    // What a consumable does, for tooltips ("  Restores 60 health", "  Cooldown 30 s (potion)").
    std::vector<std::string> consumableLines(const StackItemDef& d, const std::string& variant = {}) const;
    std::vector<std::string> mountLines(const StackItemDef& d) const; // Stage 15: a Bridle's tooltip lines
    double itemCooldownLeft(const StackItemDef& d, double* total = nullptr) const; // 0 = ready
    bool stationNearby(const std::string& block) const;
    // Action bar (ADR-0015): the server owns the layout; these run its buttons and send edits.
    void useBarSlot(int slot, u16 key); // key: the bar key pressed, 0 for a mouse click
    void interact(bool hold);           // gather / open the targeted block (E, or the Interact action)
    void pickupTarget();
    void toggleFly();
    void toggleCamera();
    void rememberCamera();
    void setBarSlot(int slot, BarKind kind, const std::string& id);
    // Stage 4 combat (ClientCombat.cpp).
    bool handleCombatMessage(net::MessageType type, const net::Packet& p);
    void castAbility(const AbilityDef& a);
    // Auto attack (WoW-style): the weapon's basic attack at the current target, again whenever it's
    // ready and in range, until toggled off, the target changes or dies.
    void toggleAutoAttack();
    void startAutoAttack(net::NetId target);
    void updateAutoAttack(double now);
    bool isHostile(net::NetId id) const; // a living creature that isn't townsfolk
    bool isHiddenEntity(net::NetId id) const; // Stage 14: a hidden status is on it (drawn faint)
    static constexpr u32 kHiddenTint = 0xFFFFFF60u; // RGBA: hidden players draw at about 40%
    void updateSoftTarget();
    void updateHover();
    void cycleTarget();               // Tab: next enemy in front of you, nearest first
    bool hasCombatTarget() const { return m_game.currentTarget != 0; }
    glm::vec3 entityCentre(const sim::RemoteEntity& e) const;
    u32 viewTick() const;
    void drawCombatHud(const FrameView& view);
    void addCombatAvatars(FrameView& view, double now);
    // Stage 15 fishing (ClientFishing.cpp; docs/SKILLS.md#fishing).
    bool holdingRod() const;
    std::optional<glm::ivec3> waterUnderAim(float range) const;
    bool fishingKey(bool down); // E pressed (down) or released: true if fishing took it
    void addFishingAvatars(FrameView& view, double now);
    double abilityCooldownLeft(const AbilityDef& a) const; // max(own cooldown, global cooldown)
    // Stage 5 dungeons (ClientDungeon.cpp).
    void enterRealm(const net::RealmChange& rc);
    bool handleDungeonMessage(net::MessageType type, const net::Packet& p);
    void drawDungeonHud(const FrameView& view);
    // Town signposts (ClientSigns.cpp; docs/TOWNS.md "Signposts"): the town's name on the boards
    // of its town_sign parts. Each name is baked into a texture once; the renderer draws it on a
    // quad on both faces of the board, in the world pass (depth-tested, lit, fogged).
    struct TownSignBoard
    {
        glm::vec3 centre{0.0f}; // middle of the board (between its two faces)
        glm::vec3 along{1.0f, 0.0f, 0.0f};
        float width = 5.0f, height = 2.0f;
        std::string name;
    };
    std::vector<TownSignBoard> m_signs;
    glm::vec2 m_signsAt{1e9f, 1e9f}; // where m_signs was gathered (gathered again 32 m away)
    std::unordered_map<std::string, u32> m_signTextures; // town name -> Renderer::createSignTexture id
    std::vector<SignDraw> m_signDraws;                    // this frame's faces (FrameView::signs)
    void updateTownSigns(FrameView& view);
    // Bazaar stalls in the world (Stage 13 milestone 8, ClientSigns.cpp; docs/SOCIAL.md "Bazaar
    // stalls"): each bazaar_stall part near the camera, found in the town plan like the signposts:
    // its sign (stall_sign marker) shows the renter's name or "For Rent", and its goods stand on its
    // counter (stall_display markers): gear and parts as their models, slowly turning, anything else
    // as its icon on a card. What is rented and stocked comes from the server (m_game.stallShow).
    struct BazaarStallSpot
    {
        glm::ivec3 anchor{0};              // the stall merchant's npc_anchor cell: the stall's name in StallShow
        glm::vec3 signCentre{0.0f}, front{0.0f, 0.0f, 1.0f}, along{1.0f, 0.0f, 0.0f};
        bool hasSign = false;
        std::vector<glm::vec3> counter;    // display cells' top centres, left to right
    };
    std::vector<BazaarStallSpot> m_stallSpots;
    glm::vec2 m_stallsAt{1e9f, 1e9f};
    std::unordered_map<std::string, u32> m_stallSignTextures; // sign text -> sign texture
    std::unordered_map<std::string, u32> m_stallGoodTextures; // icon key -> sign texture (0: none)
    u32 stallGoodTexture(const SlotContent& c);
    bool m_stallDemo = false, m_stallDemoPlaced = false; // --stall-demo (offline): stalls filled with sample goods
    void updateBazaarStalls(FrameView& view);
    void stallDemo();
    // Quest marks, target, telegraph and duel rings: screen-space, but hidden by the world in
    // front of them (FrameView::marks; docs/GAME_UI.md, "World marks"). Rebuilt every frame.
    WorldMarks m_marks;
    // Stage 6A social and economy (ClientSocial.cpp; docs/SOCIAL.md).
    // Stage 6B game UI (GameUi.cpp and ui/*.cpp; docs/GAME_UI.md). The ImGui versions were removed
    // in Stage 7; ImGui is only the F1 stats strip, the F3 Debug window, name tags and the world marks
    // (m_marks: drawn with ImGui's ImDrawList, depth-tested by the renderer).
    // Stage 17 milestone 2: the player's settings (ClientSettings.cpp, ui/SettingsUi.cpp; docs/SETTINGS.md).
    void loadSettings();                // settings.json, then the flags that win over it
    void applyAllSettings();
    void applyOption(Opt o);
    void applyVolumes();                // ClientAudio.cpp
    void applyWindowMode();
    void setOption(Opt o, float v);     // the player changed it: in force at once, saved soon after
    void updateSettings(double t);
    void saveSettings();
    void openSettings(const std::string& tab = {});
    void closeSettings();
    void bindSettingsUi();
    void updateSettingsUi();
    // Stage 17 milestone 4: the player's keys (docs/SETTINGS.md#keys).
    void updateKeysTab(ui::Node& body);
    bool captureKeyEvent(const SDL_Event& ev);          // the Keys tab waits for a key: true if it took the event
    void bindKey(KeyBind b);                            // the key it waited for
    void setKeys(const KeyBinds& k);
    std::string keyLabel(KeyBind b) const;              // "Shift+P", as this keyboard has it
    void keysChanged();                                 // names on the screen follow
    std::string keyText(std::string_view text) const;   // "{key:interact}: open" with the player's own key
    struct KeyCapture
    {
        KeyAction action = KeyAction::Interact;
        int slot = 0;
        u16 modifier = 0; // Shift, Ctrl or Alt is down: the key itself, or the start of Shift+P
    };
    std::optional<KeyCapture> m_keyCapture;
    std::string m_keyNote;                              // what the last change did
    std::array<std::string, kBarKeyCount> m_barKeys;    // on the action bar's slots
    int m_keysVersion = 0;                              // for lists that name keys
    // Stage 17 milestone 3: the game menu and its Help (ui/MenuUi.cpp; docs/GAME_UI.md#the-game-menu).
    void openGameMenu();
    bool closeMenuWindow();             // Esc: Settings, Help or the menu, whichever is in front; false: none is
    void leaveWorld();                  // to the characters
    void bindMenuUi();
    void updateMenuUi();
    bool m_showMenu = false, m_showHelp = false;
    u32 teamColour(bool enemy, u32 standard) const; // `standard`, or its colour-blind-safe stand-in
    bool calm() const { return m_settings.on(Opt::ReduceFlashing); }
    Settings m_settings;
    std::filesystem::path m_settingsFile; // empty: nothing is read or saved (benchmarks)
    double m_saveSettingsAt = 0.0;
    bool m_settingsUnwritable = false;
    bool m_showSettings = false;
    bool m_focused = true;       // our window is in front
    int m_windowMode = 0;        // what the window is now (Opt::WindowMode)
    i32 m_streamRadiusTold = 0;  // the view distance the server last heard
    float m_uiScaleFlag = 0.0f;  // --ui-scale: any scale, until the player picks one
    struct HeldKey               // a key that can be held or pressed once (block, sprint)
    {
        bool down = false, on = false;
        bool read(bool now, bool toggles);
    };
    HeldKey m_sprintKey, m_blockKey;
    bool m_wasMoving = false;
    void initGameUi();
    void bindGameUi();                          // after every (re)load: hook buttons and lists
    void updateGameUi(const FrameView& view, double t);
    bool routeUiEvent(const SDL_Event& ev);     // true: the game UI used it
    void saveUiLayout();
    // Hints for new players (ui/HintUi.cpp, docs/HINTS.md).
    void loadHints();
    void saveHints();
    void bindHintUi();
    void updateHintUi(double t);
    bool uiWantsMouse() const;
    bool uiWantsText() const;
    int runUiScreenshots(const std::string& dir); // --ui-screenshot: render every screen offline
    void bindHud();
    void updateHud(const FrameView& view, double t);
    void bindInventoryUi();
    void updateInventoryUi();
    void bindCraftingUi();
    void updateCraftingUi();
    void bindCharacterUi();
    void updateCharacterUi();
    void buildSkillsTab(ui::Node& body); // Stage 10: the character window's Skills tab (ui/CharacterUi.cpp)
    void buildReputationTab(ui::Node& body); // Stage 11: its Reputation tab
    void buildAchievementsTab(ui::Node& body); // Stage 15: its Achievements tab (docs/ACHIEVEMENTS.md)
    void buildGuildsTab(ui::Node& body);     // Stage 12 milestone 11: its World Guilds tab (ui/GuildsUi.cpp)
    void buildTalentsTab(ui::Node& body);    // Stage 14 milestone 2: its Talents tab (ui/TalentsUi.cpp)
    void bindDungeonUi();
    void updateDungeonUi(const FrameView& view, double t);
    // The minimap (client/ui/MinimapUi.cpp).
    void bindMinimap();
    void updateMinimap(double t);
    void updateTownUi(double t); // the town name on the map and the banner walking in (MinimapUi.cpp)
    void setMapBlockColors(const AtlasLayout& atlas, const std::vector<BlockDef>& defs);
    ui::MapTile paintMapTile(const ColumnData& col, const ColumnData* west, const ColumnData* north, i32 ceiling) const;
    void drawMinimapMarkers(ui::DrawList& out, const ui::Rect& r);
    // The world map window (ui/WorldMapUi.cpp; docs/WORLD_MAP_AND_TRAVEL.md#the-world-map).
    void bindWorldMap();
    void bindTravelUi();
    void updateTravelUi();
    void bindSocialWindow();   // Stage 12: the Social window (O): Who, Friends, Ignore (ui/SocialUi.cpp)
    void updateSocialWindow();
    void sendWhoQuery(const std::string& filter, bool toChat); // "/who" words: a name part, a class, a level or a range like 10-15
    void bindBrokerUi(); // Stage 13: the Broker window, the market (ui/BrokerUi.cpp)
    void updateBrokerUi();
    void closeBrokerWindow();
    void sendBrokerSearch();
    void bindBazaarUi(); // Stage 13 milestone 7: the Bazaar window, at a Steward or a stall (ui/BazaarUi.cpp)
    void updateBazaarUi();
    void closeBazaarWindow();
    void bindConsignUi(); // milestone 9: the Consigner's window (ui/ConsignUi.cpp)
    void updateConsignUi();
    void closeConsignWindow();
    void bindMailWindow(); // Stage 12: the mail window at a mailbox (ui/MailUi.cpp)
    void updateMailWindow();
    void openMailbox(const glm::ivec3& cell);
    void closeMailWindow();
    void onMailSent(); // the MailSend went through: clear the form
    void bindCompanyUi();
    void updateCompanyWindow(); // milestone 8: the company window (G) // Stage 12: the charter form and company invites (ui/CompanyUi.cpp)
    void updateCompanyUi();
    void companyCommand(const std::string& args); // "/company ..."
    void bindArtificerUi(); // Stage 11 (ui/ArtificerUi.cpp)
    void updateArtificerUi();
    // Startup menus (ui/StartupUi.cpp): Login -> Server Select -> Character Select.
    void initStartupState();
    void refreshServerList(bool wait = false); // asks the Master Server; `wait`: until it has answered
    void takeServerList(const net::MasterServerListResult& list);
    void loadLocalServers();
    void askProviders();
    void pumpMasterAnswers(); // Stage 17 milestone 11: what the Master Server has answered since
    void submitStartupLogin();
    // Stage 16 milestone 5: sign in with a provider in the browser, polled from the frame loop.
    void startBrowserLogin(const std::string& provider);
    void pumpBrowserLogin();
    void finishSignIn(const net::MasterLoginResult& login);
    void forgetSession();
    void selectStartupServer(int index);
    void refreshCharacterList();
    void createStartupCharacter();
    void enterWorldFromStartup();
    // Stage 16 milestone 4: the server's character lobby behind the select and create screens.
    void connectLobby();
    void pumpLobby();
    void openCreateScreen();
    void deleteStartupCharacter();
    void openClaimBox(); // Stage 16 milestone 7: move a key file's character to this account
    void claimStartupCharacter();
    void applyStartupChoices(); // key-mode servers: the create screen's class and look, once in
    void bindStartupUi();
    void updateStartupUi();
    void updateWorldMap(double t);
    void toggleWorldMap();
    bool worldMapEvent(const SDL_Event& ev, float density); // true: the map used it
    void drawWorldMapMarkers(ui::DrawList& out, const ui::Rect& r);
    void updateQuestAreas(const glm::vec3& feet);
    const WorldGenerator* worldMapGenerator();
    void bindSocialUi();
    void updateSocialUi(const FrameView& view, double t);
    // The bank window (ui/BankUi.cpp; Stage 9).
    void bindBankUi();
    void updateBankUi();
    void closeBankWindow();
    u32 repairAllCost(double rate) const; // Stage 9: gold to repair every worn and carried piece (0: nothing to do)
    const SlotContent& bankAt(int ref) const;     // the open bank's slot (empty if none)
    int bagSlotFor(const SlotContent& c) const;    // where a withdrawal goes (-1: bag full)
    // Stage 12 milestone 10: the company vault window (ui/VaultUi.cpp).
    void bindVaultUi();
    void updateVaultUi();
    void closeVaultWindow();
    const SlotContent& vaultAt(int ref) const;     // the open vault's slot (empty if none)
    int vaultSlotFor(const SlotContent& c) const;  // where a bag slot goes in the vault (-1: full)
    static int inventoryRefOf(const ui::Node& n); // the ref of a bag, equipment or bank slot node (-1: none)
    // Quests (ui/QuestUi.cpp): the giver's dialog, the log (J) and the tracker.
    void bindQuestUi();
    void updateQuestUi();
    // Over an NPC's head: '!' it has a quest for you, '?' one is ready to hand in there, 0 none.
    char questMark(const std::string& creature) const;
    void fillSlot(ui::Node& slot, const SlotContent& c);
    // A small menu at the cursor (right clicks); any click elsewhere closes it.
    using MenuItems = std::vector<std::pair<std::string, std::function<void()>>>;
    void openMenu(const std::string& title, MenuItems items);
    bool handleSocialMessage(net::MessageType type, const net::Packet& p);
    void drawSocialHud(const FrameView& view);
    void openChat(const std::string& prefill);
    void sendTradeOffer();
    void runChatLine(const std::string& line);
    bool talkToNearest(); // Stage 17: whoever stands closest in front, when nothing usable is under the cursor
    bool interactWithNpc(); // E on an NPC: its quests or its shop (true if one was in front of you)
    void addChatLine(net::ChatChannel ch, std::string from, std::string to, std::string text, std::string tag = {}, bool gm = false);
    void sendTestChat(double t); // --chat
    void pressTestKeys(double t); // --press
    size_t m_testPressPos = 0;
    bool modCommand(const std::string& cmd, const std::string& line); // Stage 16: true if it was a moderator's command
    // Audio (ClientAudio.cpp; docs/AUDIO.md): sound events and zone music.
    void initAudio();
    void shutdownAudio();
    void updateAudio(double now);
    // Plays a sound event ("ui.click"); `at` places it in the world. Silent without audio.
    void sfx(std::string_view event, const glm::vec3* at = nullptr, float volume = 1.0f);
    void sfx(std::string_view event, const glm::vec3& at, float volume = 1.0f) { sfx(event, &at, volume); }
    // Clip events an animator passed: footstep -> "anim.footstep", sfx:<id> -> "<id>",
    // vfx:<id> -> "vfx.<id>", others -> "anim.<name>".
    void playAnimEvents(const std::vector<model::Animator::Fired>& events, const glm::vec3& at);
    void drawAudioDebug();
    // Particle effects (ClientVfx.cpp; docs/VFX.md).
    void initVfx();
    void shutdownVfx();
    void reloadVfx(bool initial);
    void setVfxQuality(int level); // 0 off, 1 low, 2 medium, 3 high
    // After buildAvatars (the anchors are fresh): moves the effects and fills view.particles.
    void updateVfx(FrameView& view, double now, float dt);
    vfx::EffectHandle playVfx(std::string_view name, const glm::vec3& at, const glm::vec3& tint = glm::vec3(1.0f), float radius = 1.0f,
        const glm::vec3& dir = glm::vec3(0.0f, 1.0f, 0.0f));
    vfx::EffectHandle playVfx(const vfx::EffectDef* def, const glm::vec3& at, const glm::vec3& tint = glm::vec3(1.0f), float radius = 1.0f,
        const glm::vec3& dir = glm::vec3(0.0f, 1.0f, 0.0f));
    // Where an entity was drawn this frame (feet, height, hands), for effects that follow it.
    struct VfxAnchor
    {
        glm::vec3 feet{0.0f}, handR{0.0f}, handL{0.0f};
        float height = 1.8f;
        double seen = 0.0;
    };
    void noteVfxAnchor(net::NetId id, const glm::vec3& feet, float yaw, float height, const glm::vec3* handR = nullptr,
        const glm::vec3* handL = nullptr);
    const VfxAnchor* vfxAnchor(net::NetId id) const;
    glm::vec3 vfxCentre(net::NetId id, const glm::vec3& fallback) const;
    void vfxCast(const net::CastEvent& e, const AbilityDef* a);
    void vfxProjectileEnd(u32 id, const glm::vec3& at, net::NetId hit);
    void vfxCombatEvent(const net::CombatEvent& ev, bool crit, bool heal);
    void vfxStatuses(net::NetId entity, const net::StatusUpdate& u);
    void vfxBlockBroken(const glm::ivec3& cell, Voxel before);
    void vfxAnimEvent(const model::ClipEvent& e, const glm::vec3& at);
    void drawVfxDebug();
    // Dev: --class ID picks the starter class once welcomed; --auto-cast a,b,c casts those
    // abilities in turn every --auto-cast-every seconds (checking effects online, docs/VFX.md).
    void updateAutoCast(double now);

    CommandLine m_cli;
    vfs::AssetSystem m_assets;
    GameContent m_content;
    SDL_Window* m_window = nullptr;
    Renderer m_renderer;
    net::ClientConnection m_net;
    bool m_imguiReady = false;
    bool m_sdlReady = false;

    // World (the job system must outlive the world that submits to it).
    std::unique_ptr<JobSystem> m_jobs;
    std::unique_ptr<ClientWorld> m_world;

    // Player / camera.
    CharacterState m_player;
    CharacterState m_playerPrev;
    CharacterParams m_params;
    float m_yaw = 0.0f, m_pitch = -0.15f; // m_yaw is the character's facing; the camera adds m_camYawOffset
    float m_camYawOffset = 0.0f;           // left-drag orbit around the character
    float m_physicsAccum = 0.0f;
    bool m_mouseLook = false;
    double m_frameTime = 0.0; // the main loop's clock (the interpolator's time base)
    bool m_lmbLook = false, m_rmbLook = false;      // which buttons (pressed in the world) are held
    float m_lookTravel = 0.0f;                        // mouse travel since the left press: small = a click
    float m_lookCursorX = 0.0f, m_lookCursorY = 0.0f; // where the cursor goes back to after looking
    bool m_spawned = false;
    bool m_showDebug = false;     // F3 Debug window
    bool m_devTools = false;      // the developer keys work: F2, F3 and, offline, F, P and O (Dev builds, or --dev-tools)
    bool m_autoWalk = false;      // --auto-walk: walk forward on its own (hitch hunting)
    bool m_autoClimb = false;     // --auto-climb: hold Space and W (climbing screenshots)
    bool m_holdDive = false;      // --spawn-water dive: Ctrl held, to stay under water for screenshots
    u32 m_playersDrawn = 0;       // other players drawn last frame (models or boxes)
    bool m_debugLabels = true;    // labels over stations and lights
    bool m_debugNavPaths = true;  // creature nav paths (servers with --debug-paths)
    bool m_hideUi = false;
    std::vector<PlacedStamp> m_pois;
    std::vector<PlacedStamp> m_nearbyStamps;
    glm::vec3 m_nearbyStampOrigin{1e9f};
    int m_poiIndex = -1;
    bool m_thirdPerson = true;
    bool m_firstPersonArms = false; // --first-person-arms: draw the arms and held weapon in first person
    float m_camDistance = 6.0f; // wanted third-person distance (mouse wheel)
    float m_camZoom = 0.3f;     // eased toward m_camDistance (smooth zoom)
    float m_camCurrent = 0.3f;  // after pulling in for terrain, eased back out
    glm::vec3 m_cameraPos{0.0f};
    float m_stepOffset = 0.0f;  // render-only height offset that eases out step-up / step-down snaps

    // Settings.
    float m_sunElevation = 0.85f; // radians above the horizon (when the sun is held still)
    float m_sunAzimuth = 0.6f;
    // Day and night (docs/TOWNS.md): the hour was m_dayHour at frame time m_dayAt. The server's
    // WorldTime sets it; offline it starts at game.json's day.start_hour (or --time). --sun and the
    // Debug window's sliders hold the sun still instead.
    DayClock m_dayClock;
    double m_dayHour = 8.0, m_dayAt = 0.0;
    bool m_sunFixed = false;
    double hourOfDay() const { return m_dayClock.advance(m_dayHour, m_frameTime - m_dayAt); }
    bool m_wireframe = false;
    float m_fov = 70.0f;

    // Frame timing.
    std::array<float, 240> m_frameMs{};
    size_t m_frameIndex = 0;
    float m_fps = 0.0f;
    VideoMemory m_vram;    // Debug window, GPU memory: refreshed twice a second while it shows
    u64 m_vramAtMs = 0;

    // Benchmark (--bench seconds): fly a fixed route over POIs and record frame times.
    struct Bench
    {
        bool active = false;
        bool observe = false; // --bench-observe: orbit the bot crowd at the hub while connected
        float orbit = 0.0f;
        double avatarSum = 0.0;
        u32 minPlayers = 32;
        float duration = 60.0f;
        float elapsed = 0.0f;
        float warmup = 0.0f;
        bool recording = false;
        std::vector<glm::vec3> route;
        size_t leg = 0;
        std::vector<float> samples;
    } m_bench;

    std::string m_host = "127.0.0.1";
    u16 m_port = net::kDefaultPort;
    std::string m_playerName;
    u32 m_protocolVersion = net::kProtocolVersion;
    bool m_quitRequested = false;

    // Online session state.
    AppFlow m_flow = AppFlow::OfflinePreview;
    StartupState m_startup;
    std::filesystem::path m_crashFolder, m_crashReport; // the report to tell the player about
    bool m_online = false;
    sim::Predictor m_predictor;
    sim::EntityInterpolator m_remotes;
    bool m_wantFly = false;
    double m_inputClock = -1.0;
    u32 m_sinceSend = 0;
    net::InputCommand m_lastInput; // the newest command made
    u32 m_lastSnapshotEntities = 0;
    struct NetRates
    {
        double since = 0.0;
        u64 lastIn = 0, lastOut = 0;
        u32 snapshots = 0;
        float inKBps = 0.0f, outKBps = 0.0f, snapshotRate = 0.0f;
    } m_netRates;
    std::optional<glm::vec3> m_cameraOverride; // bench observer camera

    // Texture hot reload (Dev builds).
    std::unique_ptr<vfs::FileWatcher> m_textureWatch;
    double m_nextTexturePoll = 0.0;
    u32 m_atlasReloads = 0;
    u32 m_atlasTiles = 0;

    // Stage 7 models (ClientModels.cpp).
    std::unique_ptr<model::ModelLibrary> m_models;
    std::optional<model::ModelAtlas> m_modelAtlas;
    model::LayerLibrary m_layerLib;
    model::CompositeAtlasCache m_compositeCache;
    u64 m_compositeFrame = 0;
    i32 m_compositeBudget = 16;
    std::optional<model::CharacterLook> m_localLook;
    std::optional<model::CharacterLook> m_serverSelfLook; // the last look the server sent for us
    std::vector<model::FaceOverride> m_faceOverridesScratch;
    std::vector<std::string> m_faceOverrideNamesScratch;
    std::unique_ptr<vfs::FileWatcher> m_modelWatch;
    double m_nextModelPoll = 0.0;
    bool m_useModels = true; // --box-avatars draws the Stage 3 boxes
    model::ModelDrawList m_modelDraw;
    std::unordered_map<u32, EntityAnim> m_entityAnims; // key 0 = our own body; kMountAnimKey | id = a rider's mount
    std::vector<u8> m_firstPersonMask;
    std::unordered_map<const model::Model*, std::vector<glm::mat4>> m_partMats; // gear parts' node matrices
    std::unordered_map<std::string, std::string> m_modelIcons; // slot icon key -> UI image name
    std::unordered_map<std::string, std::string> m_itemIcons;  // item texture key -> UI image name
    double m_lastAnimTime = 0.0;
    u32 m_modelReloads = 0;

    // Stage 3 gameplay state (mirrors the server; the server stays authoritative).
    CharacterParams m_baseParams;
    std::unique_ptr<script::ScriptHost> m_uiScripts; // client UI hooks only (tooltips)
    struct GameplayState
    {
        Inventory inv;
        StatMap stats;
        bool haveInventory = false;
        std::unordered_map<net::NetId, net::EntityAppearance> appearances;
        struct Toast { std::string text; double until; bool error; };
        std::deque<Toast> toasts;
        u32 nextRequest = 1;
        bool showInventory = false, showCrafting = false;
        std::optional<net::GatherProgress> gather;
        double gatherStart = 0.0;
        net::FishingState fishing; // Stage 15: your fishing line (ClientFishing.cpp)
        double fishingAt = 0.0;    // when it last changed phase
        std::optional<RayHit> target;     // block under the cursor / crosshair (online)
        std::optional<RayHit> lastTarget; // last world target, kept while the cursor is over a window (bar clicks)
        bool holdingUse = false;          // E (or a bar key bound to Interact) held
        u16 heldBarKey = 0;               // that bar key, released = stop gathering
        std::optional<ActionBar> bar;     // from the server (ActionBarState)
        std::string armedItem;            // placeable armed from the crafting menu: left click places, right click / Esc cancels
        bool showBuild = false;           // the crafting menu on the right is open
        bool autoAttack = false;          // Auto Attack is on (against autoAttackTarget)
        net::NetId autoAttackTarget = 0;
        double autoAttackNext = 0.0;      // earliest next swing request (throttle)
        bool showActions = false;         // Actions window (K)
        // Crafting selections.
        std::string partId, materialId, gearId;
        std::map<std::string, std::set<std::string>> addIns; // Stage 10: add-ins chosen per recipe in the crafting window
        std::vector<int> assembleSlots;
        int selectedGear = -1, selectedRune = -1;
        std::unordered_map<u32, std::string> pendingCraftAnim; // ActionResult requestId -> clip name to play on success
        double nextStationScan = 0.0;
        std::vector<std::string> nearbyStations;
        // Stage 4 combat.
        net::SelfVitals self;          // own vitals and state from the latest snapshot
        bool looting = false;          // the latest snapshot says we are checking a corpse
        bool haveSelf = false;
        bool dodgeQueued = false;      // Left Alt pressed: the next input command carries a dodge
        std::optional<net::CharacterState> character;
        struct Cooldown { double until = 0.0, total = 0.0; };
        std::unordered_map<u32, Cooldown> cooldowns; // by ability hash
        double gcdUntil = 0.0;
        struct OwnCast { u32 ability = 0; double start = 0.0, end = 0.0; bool channel = false; };
        std::optional<OwnCast> cast;
        std::unordered_map<net::NetId, OwnCast> remoteCasts;
        u32 nextCastSeq = 1;
        struct FloatText { net::NetId on = 0; glm::vec3 at{0.0f}; std::string text; u32 color = 0; float scale = 1.0f; double born = 0.0; float drift = 0.0f; };
        std::deque<FloatText> floats;
        std::unordered_map<net::NetId, double> hitFlash;
        struct StatusView { net::StatusUpdate update; double at = 0.0; };
        std::unordered_map<net::NetId, StatusView> statuses;
        struct Projectile { glm::vec3 origin{0.0f}, velocity{0.0f}; float gravity = 0.0f, maxDistance = 0.0f; double start = 0.0; u32 ability = 0; };
        std::unordered_map<u32, Projectile> projectiles;
        struct Telegraph { glm::vec3 centre{0.0f}; float radius = 1.0f; double from = 0.0, until = 0.0; u32 color = 0; };
        std::vector<Telegraph> telegraphs;
        net::NetId softTarget = 0;     // entity under the cursor (hover; the first aim assist hint)
        float softTargetDistance = 0.0f; // along the aim ray from the camera
        // What the cursor highlights (docs/GAME_UI.md, "Hover highlight"): a creature under the
        // cursor glows, a loot block glows, a harvestable block gets the wire cube. At most one.
        net::NetId hoverMob = 0;
        std::optional<glm::ivec3> hoverLoot, hoverHarvest;
        net::NetId currentTarget = 0;  // selected: left click, Tab, or right click an enemy (Esc clears)
        struct Dps { double start = 0.0, last = 0.0, total = 0.0; };
        std::unordered_map<net::NetId, Dps> dps; // your damage per target (training dummies)
        bool showCharacter = false;
        bool classPickerDismissed = false;
        // Station blocks within kStationLabelRange (debug labels while the overlay is on).
        struct StationSeen { glm::ivec3 cell; bool station; bool inReach; };
        std::vector<StationSeen> stationCells;
        // Stage 5 dungeons.
        net::RealmGate gate;              // drops old-realm traffic still in flight after a realm change
        u32 realm = 0;
        bool inDungeon = false;
        std::string dungeonId;            // the dungeon's id while inDungeon (music zones)
        std::string realmName;
        double realmBanner = 0.0;
        std::optional<net::PortalGroup> portal;
        double portalAt = 0.0;
        std::optional<net::EncounterState> encounter;
        struct Yell { net::NetId who = 0; std::string text; double until = 0.0; };
        std::deque<Yell> yells;
        struct PathView { std::vector<glm::vec3> points; double until = 0.0; };
        std::unordered_map<net::NetId, PathView> debugPaths;
        // Stage 6A social and economy.
        struct ChatLine { net::ChatChannel ch = net::ChatChannel::System; std::string from, to, text, tag; bool gm = false; }; // tag: the sender's company (Stage 12); gm: a moderator (Stage 16)
        std::string announcement;         // Stage 16: the server announcement on screen...
        double announceUntil = 0.0;       // ...until then
        std::optional<double> testChatAt; // --chat: when its next line goes out (0: all sent)
        size_t testChatPos = 0;
        std::deque<ChatLine> chat;
        bool chatScroll = false;          // a new line arrived: the chat list scrolls to the end
        double chatActiveAt = 0.0;        // last new line, typing or hover: the chat collapses some time after
        int chatChannel = 0;              // default channel for plain lines: 0 say, 1 party, 2 world, 3 company
        std::string replyTo;              // last whisper from (/r)
        std::optional<net::PartyState> party;
        std::string partyInvite;          // inviter, empty = none
        bool partyInviteRaid = false;     // Stage 15: it's a raid invite for your party
        std::optional<net::RaidState> raid;             // Stage 15 (docs/SOCIAL.md#raids)
        std::optional<net::ReadyCheckState> readyCheck; // Stage 15: the current or last ready check
        double readyCheckAt = 0.0;                      // when it came (timeLeft counts from here)
        std::vector<net::MarkerState::Mark> markers;    // Stage 15: target markers you see
        double partyInviteAt = 0.0;
        std::optional<net::TradeState> trade;
        int tradeGold = 0;
        std::vector<int> tradeSlots;      // what we're offering (mirrors the server's echo)
        std::vector<u32> tradeCounts;     // of each (0 = the whole stack)
        std::optional<net::VendorStock> vendor;
        int vendorTab = 0;
        std::optional<net::MarketState> market; // Stage 13: the open Broker window (ui/BrokerUi.cpp)
        struct BrokerUi
        {
            int tab = 0;                       // Browse, My Listings, Sell
            int kind = 0, slot = 0, tier = 0, sort = 0; // the Browse filters (kKinds, EquipSlot, tier, kSorts)
            int page = 0;
            bool searched = false;             // Browse asked for its first page
            int sellSlot = -1, days = 0;       // Sell: the bag slot picked, and for how long
        } broker;
        std::optional<net::BazaarState> bazaar; // milestone 7: the open Bazaar window (ui/BazaarUi.cpp)
        std::vector<net::StallShow::Stall> stallShow; // milestone 8: the rented stalls near you (ClientSigns.cpp)
        std::optional<net::ConsignState> consign;     // milestone 9: the open Consigner window (ui/ConsignUi.cpp)
        struct ConsignUi
        {
            int tab = 0;        // 0 For Sale, 1 Your Goods
            int leaveSlot = -1; // the bag slot picked to leave
        } consignUi;
        struct BazaarUi
        {
            int days = 1;       // to rent or renew for
            int stockSlot = -1; // the bag slot picked to put on your stall
        } bazaarUi;
        std::optional<net::BankState> bank; // Stage 9: the open bank (ui/BankUi.cpp)
        std::optional<net::CaravanState> caravan; // Stage 10: the open travel window (ui/TravelUi.cpp)
        struct Commission                         // Stage 11: the open Artificer window (ui/ArtificerUi.cpp)
        {
            net::NetId artificer = 0;
            std::string name;
            int slot = -1;          // index into kRollSlots
            std::vector<int> focus; // GearFocus values, at most 2
            int set = -1;           // Stage 14: index into the item database's sets (-1: no set)
        };
        std::optional<Commission> commission;
        SkillSet skills;                    // Stage 10: gathering and crafting skills (docs/SKILLS.md)
        bool haveSkills = false;            // the full SkillState arrived
        std::set<std::string> recipes;      // Stage 10: recipes learned from scrolls (RecipeState); basic ones aren't listed
        std::map<std::string, i32> reputation; // Stage 11: standing per faction (RepState); missing = 0
        std::map<std::string, net::AchievementState::Entry> achievements; // Stage 15: progress or done (AchievementState)
        std::string title;                     // Stage 15: the title worn
        net::FriendsState friends;             // Stage 12: friends and ignore list (FriendsState; docs/SOCIAL.md#friends-and-ignore)
        net::MapView worldMap;            // Stage 10: explored cells, visited towns, bind point (the world map)
        int bankTab = 0;
        std::optional<net::CompanyVault> vault; // Stage 12 milestone 10: the open company vault
        int vaultTab = 0;
        net::DuelState duel;
        double duelAt = 0.0;              // when the DuelState arrived (counts timeLeft down)
        // Quests (QuestUi.cpp; docs/QUESTS.md).
        QuestLog quests;                  // as the server last sent it
        double questsAt = 0.0;            // Stage 11: when it arrived (m_frameTime; timed quests count down from here)
        int questReward = -1;             // Stage 11: the choose_one reward picked in the dialog (-1 = none yet)
        std::optional<net::QuestOffer> questOffer; // the open quest dialog
        std::optional<net::DialogueState> dialogue; // Stage 11: the npc's line and answers (docs/DIALOGUE.md)
        std::optional<net::LootState> loot;         // v22: loot dialog for a corpse or lootable block
        std::vector<net::GroupLootBox> groupLoot;    // v24 (Stage 15): the party's loot boxes to vote on
        double groupLootAt = 0.0;                   // when they came (their timeLeft counts from here)
        double questOfferAt = 0.0;                 // when it arrived (SDL seconds; for healReadyIn)
        std::string questPick;            // the quest the dialog shows
        bool showQuests = false;          // the quest log (J)
        bool showSocial = false;          // Stage 12: the Social window (O)
        std::string socialTab = "who";    // who, friends, ignore
        std::optional<net::WhoList> who;  // the last WhoList
        bool whoToChat = false;           // the last query came from /who: print the answer in chat
        net::MailState mail;              // Stage 12: your mailbox (newest first)
        bool showMail = false;            // Stage 12: the mail window (opened at a mailbox)
        std::optional<glm::ivec3> mailboxAt; // the mailbox it was opened at (walking away closes it)
        bool mailSending = false;         // its Send tab (false: the Inbox)
        u32 mailOpen = 0;                 // the letter the Inbox shows
        std::vector<int> mailSlots;       // Send: bag slots attached
        std::vector<u32> mailCounts;      // and how many of each (0: the whole slot)
        u32 mailSendRequest = 0;          // the MailSend waiting for its answer
        net::CompanyState company;        // Stage 12: your company (id 0: none), or a registrar's charter form
        net::NetId charterHidden = 0;     // the registrar whose charter form was closed (it stays shut)
        net::NetId hallHidden = 0;        // milestone 9: likewise the Hall Clerk whose ledger was closed
        std::optional<net::CompanyInvite> companyInvite; // waiting for an answer
        double companyInviteAt = 0.0;
        bool showCompany = false;         // milestone 8: the company window (G)
        // Its text box: invite a name (empty), or a note for this member ("note:Name"), or the message of the day ("motd").
        std::string companyEdit;
        std::string questSel;             // selected in the log
        std::string trackedQuest;         // single quest tracked on the HUD tracker, minimap & world map
    } m_game;

    DiscordPresence m_discord;
    // Audio (ClientAudio.cpp). The engine is null when audio is off (--no-audio, no device).
    std::unique_ptr<audio::AudioEngine> m_audio;
    AudioDevice m_audioDevice;
    std::unique_ptr<vfs::FileWatcher> m_audioWatch;
    double m_nextAudioPoll = 0.0;
    std::vector<PlacedStamp> m_audioPlacements; // POIs around the player, for stamp music zones
    std::vector<audio::StampArea> m_audioStamps;
    glm::vec2 m_audioStampsAt{1e9f};
    u64 m_audioWorldResets = ~0ull; // m_audioStamps name stamps the generator owns: list again after a world reset
    std::vector<model::Animator::Fired> m_animEvents; // scratch for animate()

    // Particle effects (ClientVfx.cpp). Null when off.
    std::unique_ptr<vfx::ParticleSystem> m_vfx;
    std::shared_ptr<const vfx::VfxDefs> m_vfxDefs;
    vfx::ParticleDrawList m_particleDraw;
    std::vector<vfx::EffectLight> m_vfxLights;
    std::unique_ptr<vfs::FileWatcher> m_vfxWatch;
    double m_nextVfxPoll = 0.0, m_nextBlockFxScan = 0.0;
    int m_vfxQuality = 3;
    std::unordered_map<net::NetId, VfxAnchor> m_vfxAnchors;
    struct CastFx { vfx::EffectHandle handles[2] = {0, 0}; }; // one per hand
    std::unordered_map<net::NetId, CastFx> m_castFx;
    struct ProjectileFx { vfx::EffectHandle handle = 0; u32 ability = 0; };
    std::unordered_map<u32, ProjectileFx> m_projectileFx;
    std::unordered_map<net::NetId, std::unordered_map<u32, vfx::EffectHandle>> m_statusFx; // entity -> status -> loop
    std::unordered_map<u64, vfx::EffectHandle> m_blockFx; // fire blocks by cell
    std::unordered_map<u64, vfx::EffectHandle> m_stampFx; // stamp decorations & standalone VFX by (poiKey, index)
    struct VfxArea { double at = 0.0; glm::vec3 point{0.0f}; std::string ability; glm::vec3 tint{1.0f}; float radius = 1.0f; };
    std::vector<VfxArea> m_vfxAreas; // ground AoEs waiting to land
    std::unordered_set<net::NetId> m_vfxDead;
    std::unordered_map<net::NetId, vfx::EffectHandle> m_lootFx; // looping shimmer on dead mobs with loot
    std::string m_vfxDemoName; // --vfx NAME
    u32 m_vfxDemoTint = 0xFF8040FFu;
    float m_vfxDemoRadius = 3.0f;
    float m_vfxDemoAhead = 4.0f, m_vfxDemoEvery = 2.0f; // --vfx-ahead M, --vfx-every S
    double m_vfxDemoNext = 0.0;
    vfx::EffectHandle m_vfxDemo = 0;
    std::vector<std::string> m_autoCast;
    size_t m_autoCastNext = 0;
    double m_autoCastAt = 3.0, m_autoCastEvery = 2.0;
    bool m_autoClassSent = false;
    bool m_autoSpecSent = false;
    bool m_aimCentre = false; // --auto-cast aims through the screen centre

    // Stage 6B game UI.
    ui::Ui m_ui;
    ui::DrawList m_uiDraw;
    bool m_uiReady = false, m_uiTextInput = false;
    std::unique_ptr<vfs::FileWatcher> m_uiWatch;
    double m_nextUiPoll = 0.0;
    struct UiCache
    {
        size_t chatLines = ~size_t(0);
        float chatLinesH = 0.0f;  // the chat list's height in chat.json (it shrinks to 0 when idle)
        float chatOpen = 1.0f;    // 0 collapsed .. 1 open
        double chatTickAt = 0.0;  // when chatOpen last moved
        u32 partyVersion = 0;
        std::string settingsTab = "sound";
        std::string craftTab = "refine";
        std::map<std::string, float> craftScroll; // list id -> scrollY, kept across selections and crafts
        int craftMaxAvailable = 1;                // max craftable count for the active tab's Max button
        bool craftHaveMats = false;               // filter: only items the bag has materials/parts for
        std::string charTab = "character"; // or "skills" (Stage 10), "reputation" (Stage 11), "guilds" (Stage 12), "achievements" (Stage 15)
        std::string achCategory;           // Stage 15: the achievement category shown ("" = the first)
        int craftSel = -1;
        std::string questDialogKey, questLogKey, questTrackerKey;
    } m_uiCache;
    struct Minimap
    {
        bool shown = true;
        int zoom = 0;                 // index into kZooms (blocks per pixel)
        std::vector<u32> blockColors; // per material, from the top textures
        ui::MinimapTiles tiles;
        struct Source
        {
            std::shared_ptr<const ColumnData> col, west, north; // the edges are shaded from the neighbours
        };
        std::unordered_map<ColumnCoord, Source, ColumnCoordHash> sources; // what each tile was painted from
        std::vector<u8> pixels;
        float cx = 0.0f, cz = 0.0f;   // the composed image's centre (world x / z)
        double nextCompose = 0.0;
        bool dirty = true, inDungeon = false;
        i32 ceiling = INT32_MAX;      // dungeons: blocks at or above this are cut away
        const ClientWorld* world = nullptr;
        u64 seed = 0, worldResets = 0; // a reset world drops `pois` (town parts point into the old generator)
        ColumnCoord poiCentre{INT32_MIN, INT32_MIN};
        std::vector<PlacedStamp> pois;
        // The town the player stands in (docs/TOWNS.md): its name titles the map, and walking in
        // shows it as a banner.
        std::string town, townKind;
        u64 townRegion = ~0ull;        // town region of the square the player was last in
        double townBanner = 0.0;       // the banner shows until then
    } m_map;
    struct WorldMapWindow
    {
        bool shown = false, follow = true, dragging = false;
        int zoom = 1;                  // index into kZooms (metres per pixel)
        float cx = 0.0f, cz = 0.0f;    // world x / z at the centre
        glm::vec2 dragFrom{0.0f};
        float dragCx = 0.0f, dragCz = 0.0f;
        ui::Rect imageRect;            // where the image was last drawn (logical pixels)
        ui::WorldMapTiles tiles;
        std::vector<MapCell> queue;    // explored cells still to paint, the nearest last
        // Stage 17: painted on the workers, since a cell in land not looked at before has its roads
        // planned first, which takes seconds. The jobs keep `painted` and the generator alive.
        struct Painted
        {
            std::mutex mutex;
            std::vector<std::pair<MapCell, ui::WorldTile>> tiles;
            std::atomic<bool> stale{false}; // of a world that is gone
        };
        std::shared_ptr<Painted> painted = std::make_shared<Painted>();
        std::unordered_set<MapCell, MapCellHash> painting;
        bool queueDirty = true, dirty = true, atlasWarned = false;
        size_t exploredSeen = ~size_t(0);
        std::vector<u8> pixels;
        double nextCompose = 0.0;
        const WorldGenerator* gen = nullptr;
        u64 worldResets = 0;
        struct Portal
        {
            glm::vec2 at{0.0f};
            std::string label; // Stage 15: the dungeon's name and level ("The Sunken Crypt, 6")
        };
        std::vector<Portal> portals;    // dungeon portals around portalsAt (the minimap's placements query)
        glm::ivec3 portalsAt{INT32_MIN};  // x, z bucket and zoom they were gathered for
        struct Place
        {
            glm::vec2 at{0.0f};
            std::string id;               // stamp id, or town type id for a town's square
        };
        std::vector<Place> places;        // POIs, town parts and town squares there (quest visits)
        struct QuestArea
        {
            glm::vec2 at{0.0f};           // world x / z centre of the area
            float radius = 24.0f;         // area radius in world metres
            std::string label;            // quest name shown on the map
            char mark = '!';              // '!' objective area, '?' turn-in area
            bool turnIn = false;
            bool exact = false;           // true for live NPCs or town squares
        };
        std::vector<QuestArea> questAreas;
        std::string questAreasSig;        // rebuild when active quest state changes
        glm::vec2 questAreasAt{1e9f, 1e9f};
        struct Pin
        {
            float x = 0.0f, z = 0.0f;
        };
        std::vector<Pin> pins;         // saved per character with the UI layout
    } m_worldMap;

    HintTracker m_hints{&m_content.hints};
    bool m_hintsWasDead = false, m_hintsWasFull = false;
    std::string m_hintShot; // --ui-screenshot: this one, whatever happens
};

} // namespace bq::client
