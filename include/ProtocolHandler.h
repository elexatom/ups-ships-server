//
// Created by elexa on 10/13/2026.
//

#ifndef PROTOCOL_HANDLER_H
#define PROTOCOL_HANDLER_H

#include <string>
#include <string_view>
#include <vector>

#include "ClientContext.h"
#include "LobbyManager.h"

// Spolecne zpracovani prichozich zprav (lobby i herni vlakna).
class ProtocolHandler {
public:
    // hlavni entrypoint volany TCPServerem::processClientData
    // vraci false, kdyz ma byt klient odpojen (cizi data, prilis chyb, LOGOUT)
    static bool consumeData(LobbyManager& lm, ClientContext& client, std::string_view rawData);

    // vyjme z bufferu prvni kompletni radek (bez \n a pripadneho \r), false = zadny kompletni radek
    static bool nextLine(std::string& buffer, std::string& line);

    // rozdeli text podle oddelovace, prazdne casti vynecha
    static std::vector<std::string_view> split(std::string_view text, char dlm);

    // overi a odstrani magic z prvniho tokenu, false = zprava neni nase (cizi data)
    static bool stripMagic(std::vector<std::string_view>& tokens);

    // zapocita nevalidni zpravu, false = prekrocen limit chyb -> odpojit
    static bool addStrike(ClientContext& client, std::string_view line);
};

#endif
