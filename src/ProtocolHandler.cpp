//
// Created by elexa on 10/13/2026.
//

#include "ProtocolHandler.h"
#include "CommandExec.h"
#include <iostream>


bool ProtocolHandler::consumeData(LobbyManager& lm, ClientContext& client, const std::string_view rawData) {
    client.rxBuffer.append(rawData);

    std::string line;
    while (nextLine(client.rxBuffer, line)) {
        auto tokens = split(line, ' ');
        if (tokens.empty()) continue; // prazdny radek

        if (!stripMagic(tokens)) {
            std::cerr << "[WARN] " << client.tag() << " sent data without magic, disconnecting" << std::endl;
            return false;
        }

        bool disconnReq = false;
        if (!CommandExec::dispatch(client, lm, tokens, disconnReq) && !addStrike(client, line)) return false;
        if (disconnReq) return false; // CMD LOGOUT
        if (client.state == SessionState::IN_GAME) return true; // dalsi zpravy uz cte herni vlakno
    }

    // ochrana proti nahodnym datum bez konce radku
    if (client.rxBuffer.size() > Protocol::MAX_MSG_LEN) {
        std::cerr << "[WARN] " << client.tag() << " message too long, disconnecting" << std::endl;
        return false;
    }
    return true;
}

bool ProtocolHandler::nextLine(std::string& buffer, std::string& line) {
    const size_t end = buffer.find('\n');
    if (end == std::string::npos) return false;

    line.assign(buffer, 0, end);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    buffer.erase(0, end + 1);
    return true;
}

std::vector<std::string_view> ProtocolHandler::split(std::string_view text, char dlm) {
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(dlm, start);
        if (end == std::string_view::npos) end = text.size();
        if (end > start) parts.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

bool ProtocolHandler::stripMagic(std::vector<std::string_view>& tokens) {
    if (tokens.empty() || tokens[0] != Protocol::MAGIC) return false;
    tokens.erase(tokens.begin());
    return true;
}

bool ProtocolHandler::addStrike(ClientContext& client, std::string_view line) {
    client.strikeCount++;
    std::cerr << "[WARN] " << client.tag() << " invalid \"" << line << "\" (strike " <<
        client.strikeCount << "/" << client.maxStrikes << ")" << std::endl;
    return client.strikeCount < client.maxStrikes;
}
