//
// Created by elexa on 10/13/2026.
//

#ifndef CLIENT_CONTEXT_H
#define CLIENT_CONTEXT_H

#include <chrono>
#include <string>
#include <sys/socket.h>

#include "Protocol.h"

enum class SessionState {
    CONNECTED, // ceka na prikaz LOGIN
    IN_LOBBY, // je prihlaseny, vybira roomku
    WAITING_IN_ROOM, // zalozil mistnost, ceka na druheho hrace
    IN_GAME // probiha hra, kontext vlastni herni vlakno
};

class ClientContext {
public:
    int id;
    int fd; // -1 = spojeni uz je zavrene
    std::string ipAddress;
    std::string nickname;
    SessionState state;
    int currentRoomId;

    std::string rxBuffer;
    int strikeCount;
    int maxStrikes;
    std::chrono::steady_clock::time_point lastActivity; // kdy od klienta naposledy prisla data

    ClientContext(const int socketFd, const std::string& ip, const int limit, int cid)
        : id(cid), fd(socketFd), ipAddress(ip),
          state(SessionState::CONNECTED), currentRoomId(-1), strikeCount(0), maxStrikes(limit),
          lastActivity(std::chrono::steady_clock::now()) {}

    // odesle zpravu s magic na zacatku
    void sendReply(const std::string_view msg) const {
        if (fd == -1) return;
        const std::string out = Protocol::withMagic(msg);
        send(fd, out.data(), out.size(), MSG_NOSIGNAL); // aby to cely nespadlo na SIGPIPE
    }

    // identifikace do logu: #id [nick]
    std::string tag() const {
        return "#" + std::to_string(id) + (nickname.empty() ? "" : " " + nickname);
    }
};

#endif
