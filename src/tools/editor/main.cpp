// BlockQuest Editor (Stage 7): stamps, models and animations in the runtime formats.
//   Editor [--assets DIR] [--cache DIR] [--gpu-driver direct3d12|vulkan] [--width W --height H] [--open FILE]
//   Editor --dump FILE        print a .bqmodel / .bqanim as JSON
//   Editor --import IN.json --out OUT.bqmodel   write a model from JSON (the --dump form)
//   Editor --selftest         create, save and reload one asset of each kind, then exit
//   Editor --hidden --quit-after N   smoke test: start without showing the window, quit after N s
//   Editor ... --screenshot FILE.png  also write the 20th frame to a PNG (--time T: a clip's playhead)
//   Editor --open assets/ui/theme.json [--ui-screen NAME] [--ui-select ID]   the UI tab
#include "EditorApp.h"

#include "bq/core/Log.h"

#include <SDL3/SDL_main.h> // WinMain for the Release (windowed) build

int main(int argc, char** argv)
{
    bq::CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") bq::log::setMinLevel(bq::log::Level::Debug);
    bq::editor::EditorApp app(cli);
    return app.run();
}
