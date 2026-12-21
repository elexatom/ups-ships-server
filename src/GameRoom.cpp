#include "GameRoom.h"

#include <iostream>
#include <utility>
#include <sys/epoll.h>
#include <unistd.h>

#include "ProtocolHandler.h"

using Clock = std::chrono::steady_clock;

// inicializuje herni mistnost, nastavi hrace, callbacky a vycisti hraci pole
GameRoom::GameRoom(
    int id,
    ClientContext* host,
    ClientContext* guest,
    DropCallback onDrop,
    EndCallback onEnd
) : roomId(id), hostNick(host->nickname), guestNick(guest->nickname),
    onDrop(std::move(onDrop)),
    onEnd(std::move(onEnd)) {
    players[0].client = host;
    players[1].client = guest;
    for (Player& p : players) {
        for (auto& row : p.board) row.fill('=');
    }
}

// spusti samostatne vlakno s herni smyckou
void GameRoom::start() {
    worker = std::jthread([this](const std::stop_token& stop) {
        this->gameLoop(stop);
    });
}

// ---- volano z hlavniho vlakna ----

// overi, zda hrac s danou prezdivkou patri do teto herni mistnosti
bool GameRoom::hasPlayer(const std::string& nick) const {
    return nick == hostNick || nick == guestNick;
}

// predregistruje nove pripojeneho klienta pro reconnect (volano z hlavniho vlakna)
bool GameRoom::tryReconnect(ClientContext* newClient) {
    std::lock_guard lock(reconMutex);
    if (closed || reconClient != nullptr || waitingNick != newClient->nickname) return false;

    reconClient = newClient; // herni vlakno ho prevezme v acceptReconnect
    waitingNick.clear();
    return true;
}

// ---- herni vlakno ----

// hlavni herni smycka: spravuje epoll, cte data od hracu, resi reconnect a timeouty
void GameRoom::gameLoop(const std::stop_token& stop) {
    epollFd = epoll_create1(0);
    if (epollFd < 0) {
        std::cerr << "[R#" << roomId << "] epoll_create failed" << std::endl;
        for (Player& p : players) p.client->sendReply(Protocol::SToC::EVT_GAME_ABORT);
        finish();
        return;
    }

    for (Player& p : players) watch(p.client);
    for (int i = 0; i < 2; i++) {
        players[i].client->sendReply(std::string(Protocol::SToC::EVT_GAME_START) + " " +
            players[1 - i].client->nickname + std::string(Protocol::DLM));
    }
    std::cout << "[R#" << roomId << "] started: " << hostNick << " vs " << guestNick << std::endl;

    std::array<epoll_event, 4> events{};
    while (!stop.stop_requested() && phase != RoomPhase::FINISHED) {
        const int evCount = epoll_wait(epollFd, events.data(), events.size(), 1000); // max 1 s kvuli timeoutum

        for (int i = 0; i < evCount && phase != RoomPhase::FINISHED; i++) {
            const int fd = events[i].data.fd;
            if (players[0].client->fd == fd) readFrom(0);
            else if (players[1].client->fd == fd) readFrom(1);
        }
        if (phase != RoomPhase::FINISHED) acceptReconnect();
        if (phase != RoomPhase::FINISHED) checkTimeouts();
    }

    finish();
}

// zaregistruje soket hrace do epoll instance mistnosti a aktualizuje cas aktivity
void GameRoom::watch(ClientContext* client) {
    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
    ev.data.fd = client->fd;
    epoll_ctl(epollFd, EPOLL_CTL_ADD, client->fd, &ev);
    client->lastActivity = Clock::now();
}

// precte prichozi data ze soketu hrace do jeho bufferu a spusti jejich zpracovani
void GameRoom::readFrom(int idx) {
    ClientContext& client = *players[idx].client;
    std::array<char, 1024> buffer{};

    while (phase != RoomPhase::FINISHED) {
        const ssize_t n = read(client.fd, buffer.data(), buffer.size());
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return; // vse precteno
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { // odpojeni nebo chyba cteni
            std::cout << "[R#" << roomId << "] " << client.nickname << " disconnected" << std::endl;
            playerLost(idx);
            return;
        }

        client.lastActivity = Clock::now();
        client.rxBuffer.append(buffer.data(), n);
        if (!processMessages(idx)) {
            kick(idx);
            return;
        }
    }
}

// zpracuje kompletni zpravy v bufferu hrace, false = hrace vyhodit
bool GameRoom::processMessages(int idx) {
    ClientContext& client = *players[idx].client;
    std::string line;

    while (phase != RoomPhase::FINISHED && ProtocolHandler::nextLine(client.rxBuffer, line)) {
        auto tokens = ProtocolHandler::split(line, ' ');
        if (tokens.empty()) continue; // prazdny radek

        if (!ProtocolHandler::stripMagic(tokens)) {
            std::cerr << "[R#" << roomId << "] " << client.nickname << " sent data without magic" << std::endl;
            return false;
        }
        if (!executeCmd(idx, tokens) && !ProtocolHandler::addStrike(client, line)) return false;
    }
    return client.rxBuffer.size() <= Protocol::MAX_MSG_LEN;
}

// vraci false pro nevalidni zpravu (zapocita se chyba)
bool GameRoom::executeCmd(int idx, const std::vector<std::string_view>& tokens) {
    ClientContext& client = *players[idx].client;
    if (tokens.size() < 2 || tokens[0] != Protocol::OpCode::PREFIX) {
        client.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }

    const std::string_view op = tokens[1];

    if (op == Protocol::OpCode::PING && tokens.size() == 2) {
        client.sendReply(Protocol::SToC::ACK_PONG);
        return true;
    }

    if (op == Protocol::OpCode::PLACE_SHIPS && tokens.size() == 3) {
        // rozmistovat lze i behem pauzy, souper k tomu neni potreba
        if (phase != RoomPhase::GAME_SETUP || players[idx].ready) {
            client.sendReply(Protocol::SToC::ERR_BAD_STATE);
            return false;
        }
        return placeShips(idx, tokens[2]);
    }

    if (op == Protocol::OpCode::FIRE && tokens.size() == 4) {
        if (phase != RoomPhase::BATTLE || onTurn != idx) {
            client.sendReply(Protocol::SToC::ERR_BAD_STATE);
            return false;
        }
        if (disconIdx != -1) {
            // souper je odpojen a hra stoji; klient to jeste nemusel vedet, takze to neni jeho chyba
            client.sendReply(Protocol::SToC::ERR_PAUSED);
            return true;
        }
        return fire(idx, tokens[2], tokens[3]);
    }

    // znamy prikaz se spatnym poctem parametru, nebo prikaz, ktery do hry nepatri
    const bool known = op == Protocol::OpCode::PING || op == Protocol::OpCode::PLACE_SHIPS || op == Protocol::OpCode::FIRE;
    client.sendReply(known ? Protocol::SToC::ERR_SYNTAX : Protocol::SToC::ERR_BAD_STATE);
    return false;
}

// zpracuje a overi rozmisteni lodi hrace v pripravne fazi hry
bool GameRoom::placeShips(int idx, std::string_view shipData) {
    Player& player = players[idx];
    if (!parseFleet(shipData, player)) {
        player.client->sendReply(Protocol::SToC::ERR_SHIPS_FAIL);
        return false;
    }

    player.client->sendReply(Protocol::SToC::ACK_SHIPS_OK);
    std::cout << "[R#" << roomId << "] " << player.client->nickname << " placed ships" << std::endl;

    if (players[0].ready && players[1].ready) {
        phase = RoomPhase::BATTLE;
        onTurn = 0; // zacina host
        if (disconIdx == -1) sendTurn(); // behem pauzy posle tah az reconnect
    }
    return true;
}

// naparsuje a zkontroluje flotilu "x,y,delka,H|V;..."
bool GameRoom::parseFleet(std::string_view shipData, Player& out) {
    const auto ships = ProtocolHandler::split(shipData, ';');
    if (ships.size() != Protocol::FLEET_SIZE) return false;

    Board board{};
    for (auto& row : board) row.fill('=');
    auto missing = Protocol::SHIPS_OF_LENGTH; // kolik lodi dane delky jeste chybi
    std::array<int, Protocol::FLEET_SIZE> health{};
    int cells = 0;

    for (size_t id = 0; id < ships.size(); id++) {
        const auto parts = ProtocolHandler::split(ships[id], ',');
        int x = 0, y = 0, len = 0;
        if (parts.size() != 4 || !Protocol::parseInt(parts[0], x) || !Protocol::parseInt(parts[1], y) ||
            !Protocol::parseInt(parts[2], len))
            return false;
        if (parts[3] != "H" && parts[3] != "V") return false;
        if (len < 1 || len >= static_cast<int>(missing.size()) || missing[len] == 0) return false; // lod navic
        missing[len]--;

        const bool horizontal = parts[3] == "H";
        const char mark = static_cast<char>('0' + id);
        for (int i = 0; i < len; i++) {
            const int cx = horizontal ? x + i : x;
            const int cy = horizontal ? y : y + i;
            if (!inBounds(cx, cy) || touchesOtherShip(board, cx, cy, mark)) return false;
            board[cy][cx] = mark;
        }
        health[id] = len;
        cells += len;
    }

    out.board = board;
    out.shipHealth = health;
    out.cellsLeft = cells;
    out.ready = true;
    return true;
}

// zpracuje vystrel hrace, vyhodnoti zasah/minuti/potopeni a overi vitezstvi
bool GameRoom::fire(int idx, std::string_view xPos, std::string_view yPos) {
    ClientContext& shooter = *players[idx].client;
    Player& target = players[1 - idx];

    int x = -1, y = -1;
    if (!Protocol::parseInt(xPos, x) || !Protocol::parseInt(yPos, y)) {
        shooter.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }
    if (!inBounds(x, y)) {
        shooter.sendReply(Protocol::SToC::ERR_BOUNDS);
        return false;
    }

    char& cell = target.board[y][x];
    if (cell == 'X' || cell == 'O') { // sem uz se strilelo
        shooter.sendReply(Protocol::SToC::ERR_ALREADY_SHOT);
        return false;
    }

    std::string result = "MISS";
    if (cell == '=') {
        cell = 'O';
    } else { // zasah lode, v poli je jeji id
        const int shipId = cell - '0';
        cell = 'X';
        target.cellsLeft--;
        target.shipHealth[shipId]--;
        result = "HIT";
        if (target.shipHealth[shipId] == 0) {
            result = "SUNK";
            markAroundSunk(target.board, x, y);
        }
    }

    const std::string pos = std::to_string(x) + " " + std::to_string(y) + " " + result + std::string(Protocol::DLM);
    shooter.sendReply(std::string(Protocol::SToC::ACK_FIRE_RES) + " " + pos);
    target.client->sendReply(std::string(Protocol::SToC::EVT_OPP_FIRED) + " " + pos);

    if (target.cellsLeft == 0) {
        const std::string winMsg = std::string(Protocol::SToC::EVT_GAME_OVER) + " " + shooter.nickname + std::string(Protocol::DLM);
        for (Player& p : players) p.client->sendReply(winMsg);
        std::cout << "[R#" << roomId << "] " << shooter.nickname << " won" << std::endl;
        phase = RoomPhase::FINISHED;
    } else if (result == "MISS") {
        onTurn = 1 - idx;
        sendTurn();
    }
    return true;
}

// odesle obema hracum informaci o tom, kdo je prave na tahu
void GameRoom::sendTurn() {
    const std::string msg = std::string(Protocol::SToC::EVT_TURN) + " " + players[onTurn].client->nickname +
        std::string(Protocol::DLM);
    for (Player& p : players) p.client->sendReply(msg);
}

// sestavi synchronizacni zpravu herniho stavu pro vraciciho se hrace
// EVT SYNC_STATE <SETUP|BATTLE> <souper> <na tahu, v SETUP "-"> <moje pole> <pole soupere bez jeho lodi>
std::string GameRoom::syncState(int idx) const {
    const Player& me = players[idx];
    const Player& opp = players[1 - idx];
    const bool battle = phase == RoomPhase::BATTLE;

    std::string msg(Protocol::SToC::EVT_SYNC_STATE);
    msg += battle ? " BATTLE " : " SETUP ";
    msg += opp.client->nickname + " ";
    msg += battle ? players[onTurn].client->nickname : "-";
    msg += ' ';
    for (const auto& row : me.board) msg.append(row.begin(), row.end());
    msg += ' ';
    for (const auto& row : opp.board) {
        for (char cell : row) msg += (cell == 'X' || cell == 'O') ? cell : '='; // lode soupere se neprozrazuji
    }
    msg += Protocol::DLM;
    return msg;
}

// ---- vypadky ----

// uzavre soket hrace a odebere jej z epoll instance
void GameRoom::closeConnection(int idx) {
    ClientContext& client = *players[idx].client;
    epoll_event ev{};
    epoll_ctl(epollFd, EPOLL_CTL_DEL, client.fd, &ev);
    close(client.fd);
    client.fd = -1;
}

// spojeni s hracem ztraceno -> pauza a cekani na navrat
void GameRoom::playerLost(int idx) {
    closeConnection(idx);

    if (disconIdx != -1) { // chybi uz oba hraci, neni na koho cekat
        std::cout << "[R#" << roomId << "] both players lost, game aborted" << std::endl;
        phase = RoomPhase::FINISHED;
        return;
    }

    disconIdx = idx;
    disconSince = Clock::now();
    {
        std::lock_guard lock(reconMutex);
        waitingNick = players[idx].client->nickname;
    }
    players[1 - idx].client->sendReply(Protocol::SToC::EVT_OPP_DISC);
    std::cout << "[R#" << roomId << "] " << players[idx].client->nickname << " lost, game paused (max " <<
        Protocol::RECONNECT_TIMEOUT_SEC << " s)" << std::endl;
}

// prilis mnoho nevalidnich zprav nebo cizi data
void GameRoom::kick(int idx) {
    std::cerr << "[R#" << roomId << "] " << players[idx].client->nickname << " kicked, game aborted" << std::endl;
    closeConnection(idx);
    players[1 - idx].client->sendReply(Protocol::SToC::EVT_GAME_ABORT);
    phase = RoomPhase::FINISHED;
}

// prevezme nove pripojeneho klienta, obnovi stav hry a informuje soupere
void GameRoom::acceptReconnect() {
    ClientContext* newClient = nullptr;
    {
        std::lock_guard lock(reconMutex);
        newClient = std::exchange(reconClient, nullptr);
    }
    if (newClient == nullptr) return;

    const int idx = disconIdx;
    const int oldCid = players[idx].client->id;
    players[idx].client = newClient;
    disconIdx = -1;
    onDrop(oldCid); // stary kontext uz nikdo nepouziva
    watch(newClient);

    newClient->sendReply(Protocol::SToC::ACK_RECONNECT);
    newClient->sendReply(syncState(idx));
    players[1 - idx].client->sendReply(Protocol::SToC::EVT_OPP_RECON);
    if (phase == RoomPhase::BATTLE) sendTurn();
    std::cout << "[R#" << roomId << "] " << newClient->nickname << " reconnected" << std::endl;
}

// kontroluje vyprseni casu na reconnect i neaktivitu pripojenych hracu
void GameRoom::checkTimeouts() {
    const auto now = Clock::now();

    if (disconIdx != -1 && now - disconSince >= std::chrono::seconds(Protocol::RECONNECT_TIMEOUT_SEC)) {
        std::cout << "[R#" << roomId << "] " << players[disconIdx].client->nickname << " did not return, game aborted"
            << std::endl;
        players[1 - disconIdx].client->sendReply(Protocol::SToC::EVT_GAME_ABORT);
        phase = RoomPhase::FINISHED;
        return;
    }

    // hrac, od ktereho dlouho nic neprislo (ani PING), je nedostupny, i kdyz se TCP spojeni neukoncilo
    for (int idx = 0; idx < 2 && phase != RoomPhase::FINISHED; idx++) {
        const ClientContext& client = *players[idx].client;
        if (client.fd != -1 && now - client.lastActivity > std::chrono::seconds(Protocol::CLIENT_TIMEOUT_SEC)) {
            std::cout << "[R#" << roomId << "] " << client.nickname << " silent for " <<
                Protocol::CLIENT_TIMEOUT_SEC << " s" << std::endl;
            playerLost(idx);
        }
    }
}

// konec hry: pripojene hrace vrati do lobby, kontexty bez spojeni preda k odstraneni
void GameRoom::finish() {
    ClientContext* pending = nullptr;
    {
        std::lock_guard lock(reconMutex);
        closed = true;
        waitingNick.clear();
        pending = std::exchange(reconClient, nullptr);
    }

    std::vector<int> back;
    std::vector<int> dead;
    if (pending != nullptr) {
        // hrac se vracel do hry, ktera mezitim skoncila a jeho LOGIN dokoncime jako bezne prihlaseni
        pending->sendReply(std::string(Protocol::SToC::ACK_LOGIN) + " " + pending->nickname + std::string(Protocol::DLM));
        back.push_back(pending->id);
    }
    for (Player& p : players) {
        if (p.client->fd == -1) {
            dead.push_back(p.client->id);
        } else {
            epoll_event ev{};
            epoll_ctl(epollFd, EPOLL_CTL_DEL, p.client->fd, &ev);
            back.push_back(p.client->id);
        }
    }

    if (epollFd != -1) close(epollFd);
    std::cout << "[R#" << roomId << "] closed" << std::endl;
    onEnd(roomId, back, dead); // posledni krok vlakna
}

// ---- pomocne funkce ----

// overi, zda zadane souradnice lezi uvnitr herni desky
bool GameRoom::inBounds(int x, int y) {
    return x >= 0 && x < Protocol::BOARD_SIZE && y >= 0 && y < Protocol::BOARD_SIZE;
}

// je pole (x, y) obsazene, nebo sousedi (i rohem) s jinou lodi nez ship
bool GameRoom::touchesOtherShip(const Board& board, int x, int y, char ship) {
    for (int ny = y - 1; ny <= y + 1; ny++) {
        for (int nx = x - 1; nx <= x + 1; nx++) {
            if (inBounds(nx, ny) && board[ny][nx] != '=' && board[ny][nx] != ship) return true;
        }
    }
    return false;
}

// po potopeni oznaci okoli lode jako vedle, lod tam byt nemuze
void GameRoom::markAroundSunk(Board& board, int x, int y) {
    const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto& dir : dirs) {
        // vsechna pole lode v jednom smeru od zasahu
        for (int cx = x, cy = y; inBounds(cx, cy) && board[cy][cx] == 'X'; cx += dir[0], cy += dir[1]) {
            for (int ny = cy - 1; ny <= cy + 1; ny++) {
                for (int nx = cx - 1; nx <= cx + 1; nx++) {
                    if (inBounds(nx, ny) && board[ny][nx] == '=') board[ny][nx] = 'O';
                }
            }
        }
    }
}
