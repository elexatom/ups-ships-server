//
// Tomas Elexa
//

#ifndef TCP_SERVER_H
#define TCP_SERVER_H

#include "ServerConfig.h"
#include "ClientContext.h"
#include "Protocol.h"

#include <unordered_map>
#include <sys/epoll.h>

#include "LobbyManager.h"

class TCPServer {
private:
    int nextId = 1;
    ServerConfig serverSpecs;
    int mainFd;
    int epollQueueFd;
    bool isRunning;
    LobbyManager lm;

    std::unordered_map<int, ClientContext> connectedClients; // clientId -> ClientContext
    std::unordered_map<int, int> fdToCId; // fd -> clientId

    void startListening();
    static void setNonBlocking(int fd);
    void acceptConnection();
    void processClientData(int clientFd);
    void removeClient(int cid);
    void removeIdleClients();

public:
    TCPServer(const ServerConfig& specs);
    ~TCPServer();

    void startSrv();
    void stopSrv();
};

#endif
