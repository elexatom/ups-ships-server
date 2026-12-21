#include "LobbyManager.h"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <sys/epoll.h>

#include "Protocol.h"

// overi, zda je vlaidni identifikator (prezdivka, nazev mistnosti)
bool LobbyManager::isValidIdentifier(std::string_view idf) {
    if (idf.length() < 3 || idf.length() > 16) return false;
    return std::ranges::all_of(idf, [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

// zpracuje prihlaseni klienta, overi format a dostupnost prezdivky nebo zahaji navrat do rozehrane hry
bool LobbyManager::loginClient(ClientContext& client, std::string_view nick) {
    if (!isValidIdentifier(nick)) {
        client.sendReply(Protocol::SToC::ERR_NICK_FORMAT);
        return false;
    }

    std::string nickStr(nick);
    if (rejoinGame(client, nickStr)) return true; // hrac se vraci do rozehrane hry

    if (activeNicknames.contains(nickStr)) {
        client.sendReply(Protocol::SToC::ERR_NICK_TAKEN);
        return true; // neni poruseni protokolu
    }

    client.nickname = nickStr;
    client.state = SessionState::IN_LOBBY;
    activeNicknames[nickStr] = client.id;

    std::string ack = std::string(Protocol::SToC::ACK_LOGIN) + " " + nickStr + std::string(Protocol::DLM);
    client.sendReply(ack);
    std::cout << "[AUTH] #" << client.id << " logged in as " << nickStr << std::endl;
    return true;
}

// pokud hra ceka na navrat hrace s touto prezdivkou, preda ji novy kontext (odpovi uz herni vlakno)
bool LobbyManager::rejoinGame(ClientContext& client, const std::string& nick) {
    for (auto& [roomId, game] : activeGames) {
        if (!game->hasPlayer(nick)) continue;

        // kontext pripravit predem, po uspesnem tryReconnect ho uz muze pouzivat herni vlakno
        client.nickname = nick;
        client.state = SessionState::IN_GAME;
        client.currentRoomId = roomId;
        if (!game->tryReconnect(&client)) { // hrac je stale pripojen nebo hra prave konci
            client.nickname.clear();
            client.state = SessionState::CONNECTED;
            client.currentRoomId = -1;
            return false;
        }

        epoll_event dummy{};
        epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, client.fd, &dummy); // socket dal cte herni vlakno
        activeNicknames[nick] = client.id;
        std::cout << "[AUTH] #" << client.id << " " << nick << " returns to room #" << roomId << std::endl;
        return true;
    }
    return false;
}

// odhlasi klienta, odstrani jim vytvorenou cekajici mistnost a uvolni jeho prezdivku
void LobbyManager::logoutClient(ClientContext& client) {
    if (client.state == SessionState::WAITING_IN_ROOM) {
        rooms.erase(client.currentRoomId);
    }

    auto nick = activeNicknames.find(client.nickname);
    if (nick != activeNicknames.end() && nick->second == client.id) {
        activeNicknames.erase(nick);
    }
}

// sestavi a odesle klientovi seznam vsech existujicich mistnosti a jejich obsazenost
void LobbyManager::sendRoomList(const ClientContext& client) const {
    std::ostringstream ostream;
    ostream << Protocol::SToC::ACK_ROOMS << " " << rooms.size();
    for (const auto& [id, room] : rooms) {
        int count = (room.guestId == -1) ? 1 : 2;
        ostream << " " << id << ":" << room.roomName << ":" << count << "/2";
    }
    ostream << Protocol::DLM;
    client.sendReply(ostream.str());
}

// vytvori novou herni mistnost s danym nazvem a nastavi klienta jako cekajiciho hostitele
bool LobbyManager::createRoom(ClientContext& client, std::string_view roomName) {
    if (!isValidIdentifier(roomName)) {
        client.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }

    if (rooms.size() >= static_cast<size_t>(maxRoomsLimit)) {
        client.sendReply(Protocol::SToC::ERR_ROOM_LIMIT);
        return true;
    }

    int id = nextRoomId++;
    rooms[id] = RoomInfo{id, std::string(roomName), client.id, -1};
    client.state = SessionState::WAITING_IN_ROOM;
    client.currentRoomId = id;

    std::string ack = std::string(Protocol::SToC::ACK_JOIN) + " " + std::to_string(id) + std::string(Protocol::DLM);
    client.sendReply(ack);
    std::cout << "[LOBBY] " << client.nickname << " created room #" << id << " (" << roomName << ")" << std::endl;
    return true;
}

// pripoji klienta jako hosta do existujici mistnosti a spusti herni instanci ve vlastnim vlakne
bool LobbyManager::joinRoom(ClientContext& client, int roomId) {
    auto room = rooms.find(roomId);
    if (room == rooms.end()) {
        client.sendReply(Protocol::SToC::ERR_ROOM_UNKNOWN);
        return true;
    }

    RoomInfo& roomInfo = room->second;
    if (roomInfo.guestId != -1) {
        client.sendReply(Protocol::SToC::ERR_ROOM_FULL);
        return true;
    }

    roomInfo.guestId = client.id;
    ClientContext& hostClient = clients->at(roomInfo.hostId);

    hostClient.state = SessionState::IN_GAME;
    client.state = SessionState::IN_GAME;
    client.currentRoomId = roomId;

    std::string ack = std::string(Protocol::SToC::ACK_JOIN) + " " + std::to_string(roomId) + std::string(Protocol::DLM);
    client.sendReply(ack);

    // fd handoff - sockety hracu od ted cte herni vlakno
    epoll_event dummy{};
    epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, hostClient.fd, &dummy);
    epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, client.fd, &dummy);

    auto game = std::make_unique<GameRoom>(
        roomId, &hostClient, &client,
        [this](int cid) {
            std::lock_guard lock(eventMutex);
            droppedClients.push_back(cid);
        },
        [this](int finishedRoomId, const std::vector<int>& back, const std::vector<int>& dead) {
            std::lock_guard lock(eventMutex);
            finishedRooms.push_back(finishedRoomId);
            returnedClients.insert(returnedClients.end(), back.begin(), back.end());
            droppedClients.insert(droppedClients.end(), dead.begin(), dead.end());
        }
    );

    game->start();
    activeGames[roomId] = std::move(game);
    return true;
}

// umozni hostiteli opustit a zrusit cekajici herni mistnost a vrati ho zpet do lobby
bool LobbyManager::leaveRoom(ClientContext& client) {
    if (client.state != SessionState::WAITING_IN_ROOM) {
        client.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false;
    }

    std::cout << "[LOBBY] " << client.nickname << " left room #" << client.currentRoomId << std::endl;
    rooms.erase(client.currentRoomId);
    client.currentRoomId = -1;
    client.state = SessionState::IN_LOBBY;
    client.sendReply(Protocol::SToC::ACK_ROOM_LEFT);
    return true;
}

// zpracuje udalosti z hernich vlaken, uklidi dobehle hry, vrati hrace do epollu lobby a vrati seznam odpojenych klientu
std::vector<int> LobbyManager::processGameEvents() {
    std::vector<int> finished;
    std::vector<int> returned;
    std::vector<int> dropped;
    {
        std::lock_guard lock(eventMutex);
        finished.swap(finishedRooms);
        returned.swap(returnedClients);
        dropped.swap(droppedClients);
    }

    for (int roomId : finished) {
        rooms.erase(roomId);
        activeGames.erase(roomId); // vlakno uz dobehlo
    }

    for (int cid : returned) { // navrat hracu do lobby
        ClientContext& client = clients->at(cid);
        client.state = SessionState::IN_LOBBY;
        client.currentRoomId = -1;
        client.lastActivity = std::chrono::steady_clock::now();

        epoll_event ev{};
        ev.data.fd = client.fd;
        ev.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
        epoll_ctl(mainEpollFD, EPOLL_CTL_ADD, client.fd, &ev);
        std::cout << "[LOBBY] " << client.tag() << " back in lobby" << std::endl;
    }

    return dropped;
}
