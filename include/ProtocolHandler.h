//
// Created by elexa on 10/13/2026.
//

#ifndef PROTOCOL_HANDLER_H
#define PROTOCOL_HANDLER_H

#include "ClientContext.h"
#include <string_view>
#include <vector>

#include "LobbyManager.h"

class ProtocolHandler {
private:
    static constexpr size_t MAX_BUFFER_LIMIT = 2048;

    // tokenizer parametru
    static std::vector<std::string_view> tokenize(std::string_view mesg);

public:
    // hlavni entrypoint volany TCPServerem::processClientData
    // vraci True, if je klient OK else false kvuli poruseni protokolu
    static bool consumeData(LobbyManager& lm, ClientContext& client, std::string_view rawData);
};

#endif
