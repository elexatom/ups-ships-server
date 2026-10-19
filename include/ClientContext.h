//
// Created by elexa on 10/13/2026.
//

#ifndef CLIENT_CONTEXT_H
#define CLIENT_CONTEXT_H

#include <string>
#include <sys/socket.h>

enum class SessionState {
    CONNECTED, // ceka na prikaz LOGIN
    IN_LOBBY, // je prihlaseny, vybira roomku
    WAITING_IN_ROOM, // zalozil mistnost, ceka na druheho hrace
    IN_GAME // probiha hra
};

class ClientContext {
public:
    int id;
    int fd;
    std::string ipAddress;
    std::string nickname;
    SessionState state;
    int currentRoomId;

    std::string rxBuffer;
    int strikeCount;
    int maxStrikes;

    ClientContext(const int socketFd, const std::string& ip, const int limit, int cid)
        : id(cid), fd(socketFd), ipAddress(ip),
          state(SessionState::CONNECTED), currentRoomId(-1), strikeCount(0), maxStrikes(limit) {}

    void sendReply(const std::string_view msg) const {
        if (fd != -1) send(fd, msg.data(), msg.size(), MSG_NOSIGNAL); // aby to cely nespadlo na SIGPIPE
    }

    // identifikace do logu: #id [nick]
    std::string tag() const {
        return "#" + std::to_string(id) + (nickname.empty() ? "" : " " + nickname);
    }
};

#endif
