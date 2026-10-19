//
// Created by elexa on 10/19/2026.
//

#ifndef GAME_ROOM_H
#define GAME_ROOM_H

#include <array>
#include <functional>
#include <thread>

#include "ClientContext.h"

enum class RoomPhase {
    GAME_SETUP, // hraci rozmistuji lode
    BATTLE, // stridani tahu
    PAUSED_DISCONNECT,
    FINISHED
};

class GameRoom {
private:
    int roomId;
    int lobbyEpollFD; // pro navrat do lobby
    ClientContext* host;
    ClientContext* guest;

    RoomPhase phase;
    ClientContext* actualPlayer;

    /*
     * =  voda
     * X  zasah
     * M  vedle
     * int cisla lodi
     */
    std::array<std::array<char, 10>, 10> hostBoard{};
    std::array<std::array<char, 10>, 10> guestBoard{};
    int hostShipsLeft = 0;
    int guestShipsLeft = 0;
    std::array<int, 10> hostShipsHealth{};
    std::array<int, 10> guestShipsHealth{};
    bool hostReady = false;
    bool guestReady = false;

    int disconCounter = 0;
    ClientContext* disconPlayer = nullptr;
    std::atomic<ClientContext*> reconPlayer{nullptr};
    std::string syncState(ClientContext* player);

    std::function<void(int)> clientDropCallback; // kontext, ktery uz GameRoom nepouziva
    std::function<void(int, int, int)> gameEndCallback;
    std::jthread worker;

    void gameLoop(std::stop_token stop);
    bool processRoomMsg(ClientContext& sender, std::string_view raw);
    bool executeGCmd(ClientContext& sender, const std::vector<std::string_view>& tokens);

    bool handlePlacement(ClientContext& sender, std::string_view shipData);
    bool handleFire(ClientContext& sender, std::string_view xPos, std::string_view yPos);

    void returnPlrToL(ClientContext* player);
    static std::vector<std::string_view> splitTokens(std::string_view str, char dlm);

public:
    GameRoom(int id, int lobbyEpollFD, ClientContext* p1, ClientContext* p2,
             std::function<void(int)> onDrop, std::function<void(int, int, int)> onEnd);
    ~GameRoom();

    void start();

    bool isFinished() const {
        return phase == RoomPhase::FINISHED;
    }
    bool tryReconnect(ClientContext* newClientPtr, std::string_view reqNick);
};

#endif
