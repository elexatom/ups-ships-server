#include <iostream>
#include <stdexcept>

#include "Protocol.h"
#include "TCPServer.h"

static void printUsage(const char* program) {
    std::cerr << "Pouziti: " << program << " [ip] [port] [max_hracu] [max_mistnosti]" << std::endl
              << "  vychozi: 127.0.0.1 8765 10 5" << std::endl;
}

// nacte cele kladne cislo z parametru, jinak vrati false
static bool readNumber(const char* arg, int min, int max, int& out) {
    return Protocol::parseInt(arg, out) && out >= min && out <= max;
}

int main(int argc, char* argv[]) {
    ServerConfig config{
        .ipAddress = "127.0.0.1",
        .port = 8765,
        .maxPlayers = 10,
        .maxStrikes = 5,
        .maxRooms = 5
    };

    bool valid = argc <= 5;
    if (valid && argc > 1) config.ipAddress = argv[1];
    if (valid && argc > 2) valid = readNumber(argv[2], 1, 65535, config.port);
    if (valid && argc > 3) valid = readNumber(argv[3], 2, 1000, config.maxPlayers);
    if (valid && argc > 4) valid = readNumber(argv[4], 1, 500, config.maxRooms);
    if (!valid) {
        printUsage(argv[0]);
        return 1;
    }

    std::cout << "[SRV] config: max " << config.maxPlayers << " players, max " << config.maxRooms << " rooms" << std::endl;
    try {
        TCPServer server(config);
        server.startSrv();
    } catch (const std::exception& e) {
        std::cerr << "[ERR] " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
