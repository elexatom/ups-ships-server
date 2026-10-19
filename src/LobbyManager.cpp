//
// Created by elexa on 10/16/2026.
//

#include "LobbyManager.h"

#include <algorithm>
#include <iostream>
#include <mutex>
#include <sstream>
#include <ostream>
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
    activeNicknames[nickStr] = client.fd;

    std::string ack = std::string(Protocol::SToC::ACK_LOGIN) + " " + nickStr + std::string(Protocol::DLM);
    client.sendReply(ack);
    std::cout << "[AUTH] Client FD " << client.fd << " logged as " << nickStr << std::endl;
    return true;
}

void LobbyManager::logoutClient(ClientContext& client) {
    if (client.state == SessionState::WAITING_IN_ROOM) {
        rooms.erase(client.currentRoomId);
    }
    if (!client.nickname.empty()) {
        activeNicknames.erase(client.nickname);
    }
}

void LobbyManager::sendRoomList(const ClientContext& client) const {
    std::ostringstream ostream;
    ostream << Protocol::SToC::ACK_ROOMS << " " << rooms.size();
    for (const auto& [id, room] : rooms) {
        int count = (room.guestFd == -1) ? 1 : 2;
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
    rooms[id] = RoomInfo{id, std::string(roomName), client.fd, -1};
    client.state = SessionState::WAITING_IN_ROOM;
    client.currentRoomId = id;

    std::string ack = std::string(Protocol::SToC::ACK_JOIN) + " " + std::to_string(id) + std::string(Protocol::DLM);
    client.sendReply(ack);
    std::cout << "[LOBBY] Room #" << id << " (" << roomName << ") by " << client.nickname << std::endl;
    return true;
}

bool LobbyManager::joinRoom(ClientContext& client, int roomId) {
    std::lock_guard lock(lobbyMutex);

    std::erase_if(activeGames, [](const auto& item) {
        return item.second->isFinished();
    });

    auto room = rooms.find(roomId);
    if (room == rooms.end()) {
        client.sendReply(Protocol::SToC::ERR_ROOM_UNKNOWN);
        return true;
    }

    RoomInfo& roomInfo = room->second;
    if (roomInfo.guestFd != -1) {
        client.sendReply(Protocol::SToC::ERR_ROOM_FULL);
        return true;
    }

    roomInfo.guestFd = client.fd;
    ClientContext& hostClient = clients->at(roomInfo.hostFd);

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
        [this](int finishedRoomId, int deadCid1, int deadCid2) {
            std::lock_guard cbLock(this->lobbyMutex);
            this->rooms.erase(finishedRoomId);

            if (deadCid1 != -1 && clients->contains(deadCid1)) {
                this->logoutClient(clients->at(deadCid1));
                clients->erase(deadCid1);
            }
            if (deadCid2 != -1 && clients->contains(deadCid2)) {
                this->logoutClient(clients->at(deadCid2));
                clients->erase(deadCid2);
            }
        }
    );

    game->start();
    activeGames[roomId] = std::move(game);

    std::cout << "[LOBBY] Client " << client.nickname << " joined " << roomInfo.roomName << std::endl;
    std::cout << "[GMANAGER] Starting game " << roomInfo.roomId << std::endl;

    return true;
}

bool LobbyManager::leaveRoom(ClientContext& client) {
    if (client.state != SessionState::WAITING_IN_ROOM) {
        client.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false;
    }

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
            activeNicknames[nickName] = client.fd;

            // odregistrujeme noveho klienta z hlavniho epollu, protoze si ho bere GameRoom
            epoll_event dummy{};
            epoll_ctl(mainEpollFD, EPOLL_CTL_DEL, client.fd, &dummy);

            std::cout << "[RECONNECT] Client " << nickName << " rejoined Room #" << id << std::endl;
            return true;
        }
    }

    // nenalezeno
    client.sendReply(Protocol::SToC::ERR_NO_SESSION);
    return false;
}
