//
// Created by elexa on 10/13/2026.
//

#include "ProtocolHandler.h"
#include "CommandExec.h"
#include <iostream>


bool ProtocolHandler::consumeData(LobbyManager& lm, ClientContext& client, const std::string_view rawData) {
    client.rxBuffer.append(rawData);

    // ochrana proti nahodnym datum
    if (client.rxBuffer.size() > MAX_BUFFER_LIMIT) {
        std::cerr << "[WARN] " << client.tag() << " buffer overflow" << std::endl;
        return false;
    }

    size_t pos = 0;
    // hledani vsech kompletnich zprav zakoncenych \r\n
    while ((pos = client.rxBuffer.find("\r\n")) != std::string_view::npos) {
        const std::string_view fullMessage(client.rxBuffer.data(), pos);

        auto tokens = tokenize(fullMessage);

        bool disconnReq = false;

        if (!tokens.empty()) {
            bool isValid = false;
            isValid = CommandExec::dispatch(client, lm, tokens, disconnReq);

            if (!isValid) {
                client.strikeCount++;
                std::cerr << "[WARN] " << client.tag() << " invalid \"" << fullMessage << "\" (strike " <<
                    client.strikeCount << "/" << client.maxStrikes << ")" << std::endl;

                if (client.strikeCount >= client.maxStrikes) {
                    client.rxBuffer.erase(0, pos + 2);
                    return false; // prekrocil limit chyb -> odpojit
                }
            }
        }

        client.rxBuffer.erase(0, pos + 2); // \n\r

        if (disconnReq) return false; // CMD LOGOUT, odpojit
    }

    return true; // klient prezil
}

std::vector<std::string_view> ProtocolHandler::tokenize(std::string_view mesg) {
    std::vector<std::string_view> tokens;
    size_t start = 0;
    size_t end = mesg.find(' ');

    while (end != std::string_view::npos) {
        if (end != start) {
            tokens.push_back(mesg.substr(start, end - start));
        }
        start = end + 1;
        end = mesg.find(' ', start);
    }

    if (start < mesg.length()) tokens.push_back(mesg.substr(start));

    return tokens;
}
