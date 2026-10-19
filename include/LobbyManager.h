//
// Created by elexa on 10/16/2026.
//

#ifndef LOBBY_MANAGER_H
#define LOBBY_MANAGER_H

#include <unordered_map>
#include <vector>

#include "ClientContext.h"
#include "GameRoom.h"

struct RoomInfo {
    int roomId;
    std::string roomName;
    int hostId;
    int guestId; // -1 pokud cekame
};

class LobbyManager {
private:
    int maxRoomsLimit;
    int mainEpollFD = -1;
    std::unordered_map<int, ClientContext>* clients = nullptr;

    int nextRoomId = 1;
    std::unordered_map<int, RoomInfo> rooms; // roomId -> RoomInfo
    std::unordered_map<std::string, int> activeNicknames; // nickname -> clientId
    std::unordered_map<int, std::unique_ptr<GameRoom>> activeGames;
    std::vector<int> droppedClients; // clientId k odstraneni, plni GameRoom vlakna
    std::mutex lobbyMutex;

    static bool isValidIdentifier(std::string_view idf);

public:
    explicit LobbyManager(int maxRoomsLimit) : maxRoomsLimit(maxRoomsLimit) {}

    bool loginClient(ClientContext& client, std::string_view nick);
    void logoutClient(ClientContext& client);

    void sendRoomList(const ClientContext& client) const;
    bool createRoom(ClientContext& client, std::string_view roomName);
    bool joinRoom(ClientContext& client, int roomId);
    bool leaveRoom(ClientContext& client);
    bool reconnectClient(ClientContext& client, std::string_view nick);

    // vola hlavni vlakno, connectedClients smi menit jen ono
    std::vector<int> takeDroppedClients();

    void bindServerContext(int epollFD, std::unordered_map<int, ClientContext>& clientList) {
        mainEpollFD = epollFD;
        clients = &clientList;
    }
};

#endif
