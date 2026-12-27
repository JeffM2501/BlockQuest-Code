// BlockQuest game client (SDL3 + SDL_GPU).
//   Client [--connect host:port] [--name NAME] [--no-connect] [--assets DIR] [--cache DIR]
//          [--gpu-driver direct3d12|vulkan] [--gpu-debug|--no-gpu-debug] [--width W --height H]
//          [--quit-after SECONDS] [--protocol-override N] [--log debug]
//          [--discord-app-id ID] [--no-discord] [--log-dir DIR]
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/vfs/AppLogs.h"

#include <SDL3/SDL_main.h> // provides WinMain for the Release (windowed) build

int main(int argc, char** argv)
{
    bq::CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") bq::log::setMinLevel(bq::log::Level::Debug);
    const auto crashes = bq::vfs::startAppLogs(cli, "client");
    bq::client::ClientApp app(cli, crashes);
    return app.run();
}
