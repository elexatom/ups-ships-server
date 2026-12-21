#include "TCPServer.h"
#include <iostream>
#include <arpa/inet.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <stdexcept>
#include <fcntl.h>
#include <array>

#include "ProtocolHandler.h"
#include "LobbyManager.h"

constexpr int MAX_EPOLL_EVENTS = 64;
constexpr int CHUNK_SIZE = 1024;

// inicializuje TCP server se zadanou konfiguraci
TCPServer::TCPServer(const ServerConfig& specs) :
    serverSpecs(specs), mainFd(-1), epollQueueFd(-1),
    isRunning(false), lm(specs.maxRooms) {}

// destruktor serveru, zajisti korektni ukonceni behu a uvolneni vsech sitovych prostredku
TCPServer::~TCPServer() {
    stopSrv();
}

// nastavi zadany socket fd do neblokujiciho rezimu
void TCPServer::setNonBlocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) throw std::runtime_error("socket fail - unable to read flags");
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        throw std::runtime_error("socket fail - unable to set non-blocking");
    }
}

// vytvori a nabinduje hlavni naslouchaci socket, nastavi epoll frontu a propoji lobby se serverem
void TCPServer::startListening() {
    mainFd = socket(AF_INET, SOCK_STREAM, 0);
    if (mainFd < 0) throw std::runtime_error("socket fail");

    int opt = 1;
    setsockopt(mainFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(serverSpecs.port);
    if (inet_pton(AF_INET, serverSpecs.ipAddress.c_str(), &addr.sin_addr) != 1) {
        throw std::runtime_error("invalid IP address " + serverSpecs.ipAddress);
    }

    if (bind(mainFd, (struct sockaddr*)&addr, sizeof(addr)) < 0) throw std::runtime_error("main socket bind fail");
    if (listen(mainFd, serverSpecs.maxPlayers)) throw std::runtime_error("listen fail");

    setNonBlocking(mainFd);

    epollQueueFd = epoll_create1(0);
    if (epollQueueFd < 0) throw std::runtime_error("epoll queue init fail");

    epoll_event event{};
    event.data.fd = mainFd;
    event.events = EPOLLIN | EPOLLET;

    if (epoll_ctl(epollQueueFd, EPOLL_CTL_ADD, mainFd, &event) < 0) {
        throw std::runtime_error("epoll queue add fail");
    }

    lm.bindServerContext(epollQueueFd, connectedClients);
}

// spusti hlavni serverovou smycku, ktera pomoci epoll obsluhuje prichozi spojeni a data klientu
void TCPServer::startSrv() {
    startListening();
    isRunning = true;
    std::cout << "[SRV] listening on " << serverSpecs.ipAddress << ":" << serverSpecs.port << std::endl;

    std::array<epoll_event, MAX_EPOLL_EVENTS> trigEvents{};

    while (isRunning) {
        // timeout 1 s, aby se pravidelne kontrolovaly herni udalosti a necinni klienti
        const int eventCnt = epoll_wait(epollQueueFd, trigEvents.data(), MAX_EPOLL_EVENTS, 1000);

        if (eventCnt < 0 && errno != EINTR) {
            std::cerr << "[ERR] epoll_wait failed" << std::endl;
            continue;
        }

        for (int i = 0; i < eventCnt; i++) {
            int activeFd = trigEvents[i].data.fd;

            if (activeFd == mainFd) acceptConnection();
            else processClientData(activeFd);
        }

        for (int cid : lm.processGameEvents()) removeClient(cid); // klienti uvolneni z her
        removeIdleClients();
    }
}

// odpoji neaktivni klienty mimo hru, kteri po stanoveny cas neposlali zadnou zpravu
void TCPServer::removeIdleClients() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<int> idle;
    for (const auto& [cid, client] : connectedClients) {
        // kontexty ve hre hlida herni vlakno
        if (client.state != SessionState::IN_GAME &&
            now - client.lastActivity > std::chrono::seconds(Protocol::CLIENT_TIMEOUT_SEC)) {
            idle.push_back(cid);
        }
    }
    for (int cid : idle) {
        std::cout << "[CONN] " << connectedClients.at(cid).tag() << " timed out" << std::endl;
        removeClient(cid);
    }
}

// prijima nova prichozi TCP spojeni, vytvari kontexty klientu a registruje je do epoll
void TCPServer::acceptConnection() {
    while (true) {
        sockaddr_in clientAddr{};
        socklen_t clientAddrLen = sizeof(clientAddr);
        int newPeerFd = accept(mainFd, (struct sockaddr*)&clientAddr, &clientAddrLen);

        if (newPeerFd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break; // zadna dalsi spojeni ve fronte
            }
            std::cerr << "[WARN] accept failed" << std::endl;
            break;
        }

        if (connectedClients.size() >= static_cast<size_t>(serverSpecs.maxPlayers)) {
            const std::string reject = Protocol::withMagic(Protocol::SToC::REJECT_FULL);
            send(newPeerFd, reject.data(), reject.size(), MSG_NOSIGNAL);
            close(newPeerFd);
            std::cout << "[CONN] rejected " << inet_ntoa(clientAddr.sin_addr) << " (server full)" << std::endl;
            continue;
        }

        setNonBlocking(newPeerFd);

        epoll_event event{};
        event.data.fd = newPeerFd;
        event.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
        epoll_ctl(epollQueueFd, EPOLL_CTL_ADD, newPeerFd, &event);

        int cid = nextId++;
        const auto entry = connectedClients.emplace(
            cid, ClientContext(newPeerFd, inet_ntoa(clientAddr.sin_addr), serverSpecs.maxStrikes, cid)
        ).first;
        fdToCId[newPeerFd] = cid;

        std::cout << "[CONN] #" << cid << " connected from " << inet_ntoa(clientAddr.sin_addr) << std::endl;
        entry->second.sendReply(Protocol::SToC::ACK_CONNECTION);
    }
}

// cte prichozi data od klienta ze soketu a predava je ke zpracovani protokolu
void TCPServer::processClientData(int clientFd) {
    const auto mapping = fdToCId.find(clientFd);
    if (mapping == fdToCId.end()) return;

    const int cid = mapping->second;
    auto& client = connectedClients.at(cid);
    std::array<char, CHUNK_SIZE> buffer{};

    while (true) {
        ssize_t bytesRead = read(clientFd, buffer.data(), buffer.size());

        if (bytesRead == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) return; // vse precteno
        if (bytesRead < 0 && errno == EINTR) continue;
        if (bytesRead <= 0) break; // chyba cteni nebo odpojeni

        client.lastActivity = std::chrono::steady_clock::now();
        // cizi data, buffer overflow, strikes nebo cmd logout -> disconnect
        if (!ProtocolHandler::consumeData(lm, client, std::string_view(buffer.data(), bytesRead))) break;
        if (client.state == SessionState::IN_GAME) return; // fd prevzal GameRoom
    }

    std::cout << "[CONN] " << client.tag() << " disconnected" << std::endl;
    removeClient(cid);
}

// odhlasi klienta z lobby, uzavre jeho soket a odstrani jeho kontext ze serveru
void TCPServer::removeClient(int cid) {
    const auto it = connectedClients.find(cid);
    if (it == connectedClients.end()) return;

    lm.logoutClient(it->second); // free nick + room
    if (it->second.fd != -1) close(it->second.fd);
    std::erase_if(fdToCId, [cid](const auto& entry) { return entry.second == cid; });
    connectedClients.erase(it);
}

// zastavi beh serveru, odpoji vsechny klienty a uzavre otevrene deskriptory
void TCPServer::stopSrv() {
    isRunning = false;
    for (const auto& [cid, client] : connectedClients) {
        if (client.fd != -1) close(client.fd);
    }
    connectedClients.clear();
    fdToCId.clear();

    if (mainFd != -1) close(mainFd);
    if (epollQueueFd != -1) close(epollQueueFd);
}
