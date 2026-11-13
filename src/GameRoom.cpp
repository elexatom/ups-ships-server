//
// Created by elexa on 10/19/2026.
//

#include "GameRoom.h"

#include <charconv>
#include <iostream>
#include <sys/epoll.h>

#include "Protocol.h"

GameRoom::GameRoom(int id, int lobbyEpollFD, ClientContext* p1, ClientContext* p2,
                   std::function<void(int)> onDrop, std::function<void(int, int, int)> onEnd)
    : roomId(id), lobbyEpollFD(lobbyEpollFD), host(p1), guest(p2),
      phase(RoomPhase::GAME_SETUP), actualPlayer(p1),
      clientDropCallback(std::move(onDrop)), gameEndCallback(std::move(onEnd)) {
    for (int y = 0; y < 10; y++) {
        hostBoard[y].fill('=');
        guestBoard[y].fill('=');
    }
}

GameRoom::~GameRoom() {
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
}

void GameRoom::start() {
    worker = std::jthread([this](const std::stop_token& stop) {
        this->gameLoop(stop);
    });
}

void GameRoom::gameLoop(std::stop_token stop) {
    int roomEpollFD = epoll_create1(0);
    if (roomEpollFD < 0) {
        std::cerr << "[R#" << roomId << "] epoll_create failed" << std::endl;
        return;
    }

    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLET | EPOLLRDHUP;

    ev.data.fd = host->fd;
    epoll_ctl(roomEpollFD, EPOLL_CTL_ADD, host->fd, &ev);

    ev.data.fd = guest->fd;
    epoll_ctl(roomEpollFD, EPOLL_CTL_ADD, guest->fd, &ev);

    host->sendReply(std::string(Protocol::SToC::EVT_GAME_START) + " " + guest->nickname + std::string(Protocol::DLM));
    guest->sendReply(std::string(Protocol::SToC::EVT_GAME_START) + " " + host->nickname + std::string(Protocol::DLM));
    std::cout << "[R#" << roomId << "] started: " << host->nickname << " vs " << guest->nickname << std::endl;

    std::array<epoll_event, 4> events{};
    std::array<char, 1024> buffer{};
    int deadCid1 = -1, deadCid2 = -1;

    while (!stop.stop_requested() && phase != RoomPhase::FINISHED) {
        int evCount = epoll_wait(roomEpollFD, events.data(), events.size(), 1000); // 1s

        ClientContext* newClient = reconPlayer.exchange(nullptr); // kontrola reconnectu
        if (newClient != nullptr) {
            // fd handoff
            const int oldCid = disconPlayer->id;
            if (host == disconPlayer) host = newClient;
            else guest = newClient;
            if (actualPlayer == disconPlayer) actualPlayer = newClient;

            disconPlayer = nullptr;
            disconCounter = 0;
            if (clientDropCallback) clientDropCallback(oldCid); // stary kontext uz nikdo nepouziva

            ev.data.fd = newClient->fd;
            epoll_ctl(roomEpollFD, EPOLL_CTL_ADD, newClient->fd, &ev);

            newClient->sendReply(Protocol::SToC::ACK_RECONNECT);
            newClient->sendReply(syncState(newClient)); // obnova stavu

            ClientContext* opp = (newClient == host) ? guest : host;
            opp->sendReply(Protocol::SToC::EVT_OPP_RECON); // oznameni protihraci

            phase = (hostReady && guestReady) ? RoomPhase::BATTLE : RoomPhase::GAME_SETUP;
            if (phase == RoomPhase::BATTLE) {
                std::string turnMsg = std::string(Protocol::SToC::EVT_TURN) + " " + actualPlayer->nickname +
                    std::string(Protocol::DLM);
                host->sendReply(turnMsg);
                guest->sendReply(turnMsg);
            }
            std::cout << "[R#" << roomId << "] " << newClient->nickname << " reconnected" << std::endl;
        }

        // kontrola timeout - 60s
        if (phase == RoomPhase::PAUSED_DISCONNECT) {
            disconCounter++;
            if (disconCounter > 60) {
                std::cout << "[R#" << roomId << "] " << disconPlayer->nickname << " timed out, game aborted" <<
                    std::endl;
                ClientContext* opp = (disconPlayer == host) ? guest : host;
                opp->sendReply(Protocol::SToC::EVT_GAME_ABORT);
                phase = RoomPhase::FINISHED;
                if (disconPlayer == host) deadCid1 = host->id;
                else deadCid2 = guest->id;
            }
        }

        // zpracovani prichozich dat
        for (int i = 0; i < evCount; i++) {
            int activeFd = events[i].data.fd;
            ClientContext* activePlr = (activeFd == host->fd) ? host : guest;
            ClientContext* opp = (activeFd == host->fd) ? guest : host;

            while (true) {
                ssize_t n = read(activeFd, buffer.data(), buffer.size());
                if (n == -1) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    n = 0; // chyba cteni
                }

                if (n == 0) {
                    std::cout << "[R#" << roomId << "] " << activePlr->nickname << " disconnected, game paused" <<
                        std::endl;
                    opp->sendReply(Protocol::SToC::EVT_OPP_DISC);

                    epoll_event dummy{}; // WSL buguje bez tohohle
                    epoll_ctl(roomEpollFD, EPOLL_CTL_DEL, activeFd, &dummy);
                    close(activeFd); // zavrit stary broken sokcet

                    disconPlayer = activePlr;
                    activePlr->fd = -1;
                    phase = RoomPhase::PAUSED_DISCONNECT; // pozastaveni hry
                    disconCounter = 0;
                    break;
                }

                std::string_view raw(buffer.data(), n);
                if (!processRoomMsg(*activePlr, raw)) {
                    std::cerr << "[R#" << roomId << "] " << activePlr->nickname << " kicked, game aborted" << std::endl;
                    opp->sendReply(Protocol::SToC::EVT_GAME_ABORT);
                    epoll_event dummy{};
                    epoll_ctl(roomEpollFD, EPOLL_CTL_DEL, activeFd, &dummy);
                    close(activeFd);
                    phase = RoomPhase::FINISHED;
                    activePlr->fd = -1;
                    if (activePlr == host) deadCid1 = host->id;
                    else deadCid2 = guest->id;
                    break;
                }
            }
        }
    }

    // navrat hracu do lobby
    if (host->fd != -1) {
        epoll_ctl(roomEpollFD, EPOLL_CTL_DEL, host->fd, nullptr);
        returnPlrToL(host);
    }

    if (guest->fd != -1) {
        epoll_ctl(roomEpollFD, EPOLL_CTL_DEL, guest->fd, nullptr);
        returnPlrToL(guest);
    }

    close(roomEpollFD);
    if (gameEndCallback) {
        gameEndCallback(roomId, deadCid1, deadCid2);
    }
}

void GameRoom::returnPlrToL(ClientContext* player) {
    player->state = SessionState::IN_LOBBY;
    player->currentRoomId = -1;

    epoll_event ev{};
    ev.data.fd = player->fd;
    ev.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
    epoll_ctl(lobbyEpollFD, EPOLL_CTL_ADD, player->fd, &ev);
}

bool GameRoom::processRoomMsg(ClientContext& sender, std::string_view raw) {
    sender.rxBuffer.append(raw);
    if (sender.rxBuffer.size() > 2048) return false; // buffer overflow

    size_t pos = 0;
    while ((pos = sender.rxBuffer.find(Protocol::DLM)) != std::string_view::npos) {
        std::string_view msg(sender.rxBuffer.data(), pos);
        auto tokens = splitTokens(msg, ' ');

        if (!tokens.empty()) {
            if (!executeGCmd(sender, tokens)) {
                sender.strikeCount++;
                std::cerr << "[R#" << roomId << "] " << sender.nickname << " invalid \"" << msg << "\" (strike " <<
                    sender.strikeCount << "/" << sender.maxStrikes << ")" << std::endl;
                if (sender.strikeCount >= sender.maxStrikes) {
                    sender.rxBuffer.erase(0, pos + 2);
                    return false;
                }
            }
        }

        sender.rxBuffer.erase(0, pos + 2);
    }

    return true;
}

bool GameRoom::executeGCmd(ClientContext& sender, const std::vector<std::string_view>& tokens) {
    if (tokens.size() < 2 || tokens[0] != Protocol::OpCode::PREFIX) {
        sender.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }

    std::string_view op = tokens[1];
    if (op == Protocol::OpCode::PING) {
        if (tokens.size() != 2) {
            sender.sendReply(Protocol::SToC::ERR_SYNTAX);
            return false;
        }
        sender.sendReply(Protocol::SToC::ACK_PONG);
        return true;
    }

    if (phase == RoomPhase::GAME_SETUP) {
        if (op == Protocol::OpCode::PLACE_SHIPS) {
            if (tokens.size() != 3) {
                sender.sendReply(Protocol::SToC::ERR_SYNTAX);
                return false; // spatny pocet params
            }
            return handlePlacement(sender, tokens[2]);
        }
        sender.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false; // neznamy prikaz v setupu
    }

    if (phase == RoomPhase::BATTLE) {
        if (op == Protocol::OpCode::FIRE) {
            if (tokens.size() != 4) {
                sender.sendReply(Protocol::SToC::ERR_SYNTAX);
                return false; // spatny pocet params
            }
            return handleFire(sender, tokens[2], tokens[3]);
        }
        sender.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false; // neznamy prikaz v battle
    }

    return false;
}

bool GameRoom::handlePlacement(ClientContext& sender, std::string_view shipData) {
    bool isHost = (&sender == host);
    if ((isHost && hostReady) || (!isHost && guestReady)) {
        sender.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false;
    }

    auto& board = isHost ? hostBoard : guestBoard;
    int& shipCells = isHost ? hostShipsLeft : guestShipsLeft;
    auto& shipHealth = isHost ? hostShipsHealth : guestShipsHealth;

    shipCells = 0;
    int shipId = 0;

    auto ships = splitTokens(shipData, ';');
    if (ships.empty()) {
        sender.sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
        return false;
    }

    for (auto shipStr : ships) {
        auto parts = splitTokens(shipStr, ',');
        if (parts.size() != 4) {
            sender.sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
            return false;
        }

        int x = -1, y = -1, len = -1;
        std::from_chars(parts[0].data(), parts[0].data() + parts[0].size(), x);
        std::from_chars(parts[1].data(), parts[1].data() + parts[1].size(), y);
        std::from_chars(parts[2].data(), parts[2].data() + parts[2].size(), len);
        char orient = parts[3].empty() ? '?' : parts[3][0];

        if (x < 0 || x >= 10 || y < 0 || y >= 10 || len < 1 || len > 5 || (orient != 'H' && orient != 'V')) {
            sender.sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
            return false;
        }

        for (int i = 0; i < len; i++) {
            int cx = (orient == 'H') ? x + i : x;
            int cy = (orient == 'V') ? y + i : y;
            // kontrola bounds nebo kolizi
            if (cx >= 10 || cy >= 10 || board[cy][cx] != '=') {
                sender.sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
                return false;
            }

            // zakaz dotyku s jinou lodi
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = cx + dx;
                    int ny = cy + dy;
                    if (nx >= 0 && nx < 10 && ny >= 0 && ny < 10) {
                        char n = board[ny][nx];
                        if (n != '=' && n != '0' + shipId) {
                            sender.sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
                            return false;
                        }
                    }
                }
            }

            board[cy][cx] = '0' + shipId;
            shipCells++;
        }

        shipHealth[shipId] = len; // ulozeni zasazenych casti
        shipId++;
    }

    if (isHost) hostReady = true;
    else guestReady = true;

    sender.sendReply(Protocol::SToC::ACK_SHIPS_OK);

    if (hostReady && guestReady) {
        phase = RoomPhase::BATTLE;
        actualPlayer = host;
        std::string msg = std::string(Protocol::SToC::EVT_TURN) + " " + host->nickname + std::string(Protocol::DLM);
        host->sendReply(msg);
        guest->sendReply(msg);
    }
    return true;
}

bool GameRoom::handleFire(ClientContext& sender, std::string_view xPos, std::string_view yPos) {
    if (&sender != actualPlayer) { // kontrola zda je hrac na tahu
        sender.sendReply(Protocol::SToC::ERR_BAD_STATE);
        return false;
    }

    // parse a validace souradnic
    int x = -1, y = -1;
    auto [p1, ec1] = std::from_chars(xPos.data(), xPos.data() + xPos.size(), x);
    auto [p2, ec2] = std::from_chars(yPos.data(), yPos.data() + yPos.size(), y);

    if (ec1 != std::errc() || ec2 != std::errc() ||
        p1 != xPos.data() + xPos.size() || p2 != yPos.data() + yPos.size()) {
        sender.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }

    if (x < 0 || y < 0 || x >= 10 || y >= 10) {
        sender.sendReply(Protocol::SToC::ERR_BOUNDS);
        return false;
    }

    bool isHost = (&sender == host);
    ClientContext* opp = isHost ? guest : host;
    auto& targetBoard = isHost ? guestBoard : hostBoard;
    int& targetShips = isHost ? guestShipsLeft : hostShipsLeft;
    auto& targetHealth = isHost ? guestShipsHealth : hostShipsHealth;

    std::string result = "MISS";
    char cell = targetBoard[y][x];

    if (cell >= '0' && cell <= '9') { // zasazena konkretni lod
        targetBoard[y][x] = 'X';
        targetShips--;

        int id = cell - '0';
        targetHealth[id]--;

        if (targetHealth[id] == 0) {
            result = "SUNK";

            for (int dir = 0; dir < 4; dir++) {
                int dx = (dir == 0) ? 1 : (dir == 1) ? -1 : 0;
                int dy = (dir == 2) ? 1 : (dir == 3) ? -1 : 0;
                int cx = x, cy = y;
                while (cx >= 0 && cx < 10 && cy >= 0 && cy < 10 && targetBoard[cy][cx] == 'X') {
                    for (int ny = cy - 1; ny <= cy + 1; ny++) {
                        for (int nx = cx - 1; nx <= cx + 1; nx++) {
                            if (nx >= 0 && nx < 10 && ny >= 0 && ny < 10 && targetBoard[ny][nx] == '=') {
                                targetBoard[ny][nx] = 'O';
                            }
                        }
                    }
                    cx += dx;
                    cy += dy;
                }
            }
        } else {
            result = "HIT";
        }
    } else if (cell == '=') {
        targetBoard[y][x] = 'O';
    }

    std::string pos = std::to_string(x) + " " + std::to_string(y) + " " + result + std::string(Protocol::DLM);
    sender.sendReply(std::string(Protocol::SToC::ACK_FIRE_RES) + " " + pos);
    opp->sendReply(std::string(Protocol::SToC::EVT_OPP_FIRED) + " " + pos);

    if (targetShips == 0) {
        std::string winMsg = std::string(Protocol::SToC::EVT_GAME_OVER) + " " + sender.nickname + std::string(
            Protocol::DLM);
        host->sendReply(winMsg);
        guest->sendReply(winMsg);
        std::cout << "[R#" << roomId << "] " << sender.nickname << " won" << std::endl;
        phase = RoomPhase::FINISHED;
        return true;
    }

    if (result == "MISS") {
        actualPlayer = opp;
        std::string turnMsg = std::string(Protocol::SToC::EVT_TURN) + " " + actualPlayer->nickname + std::string(
            Protocol::DLM);
        host->sendReply(turnMsg);
        guest->sendReply(turnMsg);
    }

    return true;
}

std::vector<std::string_view> GameRoom::splitTokens(std::string_view str, char dlm) {
    std::vector<std::string_view> tokens;
    size_t start = 0;
    size_t end = str.find(dlm);
    while (end != std::string_view::npos) {
        if (end != start) tokens.push_back(str.substr(start, end - start));
        start = end + 1;
        end = str.find(dlm, start);
    }
    if (start < str.length()) tokens.push_back(str.substr(start));
    return tokens;
}

std::string GameRoom::syncState(ClientContext* player) {
    bool isHost = (player == host);
    auto& hBoard = isHost ? hostBoard : guestBoard;
    auto& oppBoard = isHost ? guestBoard : hostBoard;

    std::string state = std::string(Protocol::SToC::EVT_SYNC_STATE) + " " + actualPlayer->nickname + " ";

    for (int y = 0; y < 10; y++) {
        for (int x = 0; x < 10; x++) state += hBoard[y][x];
    }
    state += " ";

    // cenzura souperova pole
    for (int y = 0; y < 10; y++) {
        for (int x = 0; x < 10; x++) {
            char cell = oppBoard[y][x];
            if (cell >= '0' && cell <= '9') state += '=';
            else state += cell;
        }
    }
    state += "\r\n";
    return state;
}

bool GameRoom::tryReconnect(ClientContext* newClientPtr, std::string_view reqNick) {
    if (phase != RoomPhase::PAUSED_DISCONNECT || !disconPlayer) return false;
    if (disconPlayer->nickname != reqNick) return false;

    reconPlayer.store(newClientPtr); // atomicke predani z hlavniho vlakna
    return true;
}
