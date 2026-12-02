// BlockQuest headless dedicated server.
//   Server [--port 27015] [--max-players 128] [--tick-rate 20] [--assets DIR] [--cache DIR]
//          [--name NAME] [--bind 127.0.0.1] [--run-seconds N] [--log debug]
#include "ServerApp.h"

#include "bq/core/Log.h"

int main(int argc, char** argv)
{
    bq::CommandLine cli(argc, argv);
    if (cli.getOr("log", "") == "debug") bq::log::setMinLevel(bq::log::Level::Debug);
    bq::server::ServerApp app(cli);
    return app.run();
}
