// BlockQuest game client (raylib + OpenGL 4.3 test branch).
//   Client [--connect host:port] [--name NAME] [--no-connect] [--assets DIR] [--cache DIR]
//          [--width W --height H] [--quit-after SECONDS] [--protocol-override N] [--log debug]
#include "ClientApp.h"

#include "bq/core/Log.h"

int main(int argc, char** argv)
{
    bq::CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") bq::log::setMinLevel(bq::log::Level::Debug);
    bq::client::ClientApp app(cli);
    return app.run();
}
