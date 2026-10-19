#include <iostream>

#include "TCPServer.h"


int main(int argc, char* argv[]) {
    ServerConfig serverConfig;
    serverConfig.ipAddress = "127.0.0.1";
    serverConfig.port = 8765;
    serverConfig.maxPlayers = 10;
    serverConfig.maxRooms = 5;
    serverConfig.maxStrikes = 5;

    auto server = TCPServer(serverConfig);

    server.startSrv();

    return 0;
}
