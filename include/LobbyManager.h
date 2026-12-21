//
// Created by elexa on 10/16/2026.
//

#ifndef LOBBY_MANAGER_H
#define LOBBY_MANAGER_H

#include <memory>
#include <mutex>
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

// Lobby: prihlaseni, mistnosti a zakladani her. Vsechno krome front udalosti pouziva jen hlavni vlakno.
class LobbyManager {
private:
    int maxRoomsLimit;
    int mainEpollFD = -1;
    std::unordered_map<int, ClientContext>* clients = nullptr;

    int nextRoomId = 1;
    std::unordered_map<int, RoomInfo> rooms; // roomId -> RoomInfo
    std::unordered_map<std::string, int> activeNicknames; // nickname -> clientId
    std::unordered_map<int, std::unique_ptr<GameRoom>> activeGames; // roomId -> hra

    // udalosti od hernich vlaken, zpracuje je hlavni vlakno v processGameEvents
    std::mutex eventMutex;
    std::vector<int> finishedRooms;
    std::vector<int> returnedClients; // hraci vraceni do lobby
    std::vector<int> droppedClients; // kontexty k odstraneni

    static bool isValidIdentifier(std::string_view idf);
    bool rejoinGame(ClientContext& client, const std::string& nick);

public:
    explicit LobbyManager(int maxRoomsLimit) : maxRoomsLimit(maxRoomsLimit) {}

    bool loginClient(ClientContext& client, std::string_view nick);
    void logoutClient(ClientContext& client);

    void sendRoomList(const ClientContext& client) const;
    bool createRoom(ClientContext& client, std::string_view roomName);
    bool joinRoom(ClientContext& client, int roomId);
    bool leaveRoom(ClientContext& client);

    // zpracuje udalosti od hernich vlaken, vraci id klientu, ktere ma server odstranit
    std::vector<int> processGameEvents();

    void bindServerContext(int epollFD, std::unordered_map<int, ClientContext>& clientList) {
        mainEpollFD = epollFD;
        clients = &clientList;
    }
};

#endif
