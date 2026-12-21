//
// Created by elexa on 10/19/2026.
//

#ifndef GAME_ROOM_H
#define GAME_ROOM_H

#include <array>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ClientContext.h"
#include "Protocol.h"

enum class RoomPhase {
    GAME_SETUP, // hraci rozmistuji lode
    BATTLE, // stridani tahu
    FINISHED
};

// Jedna hra dvou hracu ve vlastnim vlakne.
// Po dobu hry vlakno vlastni ClientContexty obou hracu (cte jejich sokety). Hlavni vlakno je dostane
// zpet az pres callback onEnd, se hrou sdili jen nemenne prezdivky a reconnect (pod reconMutex).
class GameRoom {
public:
    using Board = std::array<std::array<char, Protocol::BOARD_SIZE>, Protocol::BOARD_SIZE>;
    using DropCallback = std::function<void(int)>; // kontext, ktery uz hra nepouziva (po reconnectu)
    // (id mistnosti, hraci vraceni do lobby, kontexty k odstraneni)
    using EndCallback = std::function<void(int, const std::vector<int>&, const std::vector<int>&)>;

    GameRoom(int id, ClientContext* host, ClientContext* guest, DropCallback onDrop, EndCallback onEnd);

    void start();

    // volano z hlavniho vlakna
    bool hasPlayer(const std::string& nick) const;
    bool tryReconnect(ClientContext* newClient); // false = hrac neni odpojen nebo hra konci

private:
    struct Player {
        ClientContext* client = nullptr;
        Board board{}; // = voda, 0-8 lod (id), X zasah, O vedle
        std::array<int, Protocol::FLEET_SIZE> shipHealth{}; // zbyvajici nezasazena pole kazde lode
        int cellsLeft = 0; // zbyvajici nezasazena pole cele flotily
        bool ready = false; // lode rozmisteny
    };

    int roomId;
    const std::string hostNick; // nemenne, cte je i hlavni vlakno
    const std::string guestNick;
    std::array<Player, 2> players; // [0] host, [1] guest
    RoomPhase phase = RoomPhase::GAME_SETUP;
    int onTurn = 0; // index hrace na tahu
    int epollFd = -1;

    int disconIdx = -1; // hrac, na jehoz navrat se ceka (-1 = nikdo)
    std::chrono::steady_clock::time_point disconSince;

    // sdileno s hlavnim vlaknem
    std::mutex reconMutex;
    std::string waitingNick; // prezdivka odpojeneho hrace, prazdne = na nikoho se neceka
    ClientContext* reconClient = nullptr; // novy kontext vraciciho se hrace
    bool closed = false; // hra konci, reconnect uz neni mozny

    DropCallback onDrop;
    EndCallback onEnd;
    std::jthread worker;

    void gameLoop(const std::stop_token& stop);
    void watch(ClientContext* client);
    void readFrom(int idx);
    bool processMessages(int idx);
    bool executeCmd(int idx, const std::vector<std::string_view>& tokens);

    bool placeShips(int idx, std::string_view shipData);
    bool fire(int idx, std::string_view xPos, std::string_view yPos);
    void sendTurn();
    std::string syncState(int idx) const;

    void closeConnection(int idx);
    void playerLost(int idx);
    void kick(int idx);
    void acceptReconnect();
    void checkTimeouts();
    void finish();

    static bool parseFleet(std::string_view shipData, Player& out);
    static bool touchesOtherShip(const Board& board, int x, int y, char ship);
    static void markAroundSunk(Board& board, int x, int y);
    static bool inBounds(int x, int y);
};

#endif
