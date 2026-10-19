//
// Created by elexa on 10/16/2026.
//

#include "LobbyManager.h"

#include <algorithm>
#include <iostream>
#include <mutex>
#include <sstream>
#include <ostream>
#include <utility>
#include <sys/epoll.h>

#include "Protocol.h"

bool LobbyManager::isValidIdentifier(std::string_view idf) {
    if (idf.length() < 3 || idf.length() > 16) return false;
    return std::ranges::all_of(idf, [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

bool LobbyManager::loginClient(ClientContext& client, std::string_view nick) {
    if (!isValidIdentifier(nick)) {
        client.sendReply(Protocol::SToC::ERR_NICK_FORMAT);
        return false;
    }

    std::string nickStr(nick);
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

void LobbyManager::logoutClient(ClientContext& client) {
    if (client.state == SessionState::WAITING_IN_ROOM) {
        rooms.erase(client.currentRoomId);
    }
    // nick uvolnit jen pokud patri tomuto klientovi (po reconnectu ho vlastni novy kontext)
    auto nick = activeNicknames.find(client.nickname);
    if (nick != activeNicknames.end() && nick->second == client.id) {
        activeNicknames.erase(nick);
    }
}

std::vector<int> LobbyManager::takeDroppedClients() {
    std::lock_guard lock(lobbyMutex);
    return std::exchange(droppedClients, {});
}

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

bool LobbyManager::joinRoom(ClientContext& client, int roomId) {
    // dohrane hry nicit mimo lobbyMutex
    // destruktor joinuje vlakno, ktere muze cekat na zamek v gameEndCallback
    std::vector<std::unique_ptr<GameRoom>> finishedGames;
    {
        std::lock_guard lock(lobbyMutex);
        for (auto it = activeGames.begin(); it != activeGames.end();) {
            if (it->second->isFinished()) {
                finishedGames.push_back(std::move(it->second));
                it = activeGames.erase(it);
            } else ++it;
        }
    }
    finishedGames.clear();

    std::lock_guard lock(lobbyMutex);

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

    // fd handoff - odebrat z lobby epollu
    epoll_event dummy{};
    epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, hostClient.fd, &dummy);
    epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, client.fd, &dummy);

    // vytvoreni vlakna pro GameRoom
    auto game = std::make_unique<GameRoom>(
        roomId, mainEpollFD, &hostClient, &client,
        [this](int cid) {
            std::lock_guard cbLock(this->lobbyMutex);
            this->droppedClients.push_back(cid);
        },
        [this](int finishedRoomId, int deadCid1, int deadCid2) {
            std::lock_guard cbLock(this->lobbyMutex);
            this->rooms.erase(finishedRoomId);

            if (deadCid1 != -1) this->droppedClients.push_back(deadCid1);
            if (deadCid2 != -1) this->droppedClients.push_back(deadCid2);
        }
    );

    game->start();
    activeGames[roomId] = std::move(game);
    return true;
}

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

bool LobbyManager::reconnectClient(ClientContext& client, std::string_view nick) {
    std::lock_guard lock(lobbyMutex);
    std::string nickName(nick);

    for (auto& [id, game] : activeGames) {
        if (game->tryReconnect(&client, nickName)) {
            client.nickname = nickName;
            client.state = SessionState::IN_GAME;
            client.currentRoomId = id;
            activeNicknames[nickName] = client.id;

            // odregistrujeme noveho klienta z hlavniho epollu, protoze si ho bere GameRoom
            epoll_event dummy{};
            epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, client.fd, &dummy);
            return true;
        }
    }

    // nenalezeno
    client.sendReply(Protocol::SToC::ERR_NO_SESSION);
    return false;
}
