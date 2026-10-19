//
// Tomas Elexa
//

#ifndef SERVER_CONFIG_H
#define SERVER_CONFIG_H

#include <string>

struct ServerConfig {
    std::string ipAddress;
    int port;
    int maxPlayers;
    int maxStrikes;
    int maxRooms;
};

#endif
