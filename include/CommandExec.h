//
// Created by elexa on 10/19/2026.
//

#ifndef COMMAND_EXEC_H
#define COMMAND_EXEC_H

#include <vector>
#include <string_view>

#include "ClientContext.h"
#include "LobbyManager.h"

class CommandExec {
public:
    // vraci false, kdyz prikaz porusil protokol
    // nastavi se disconn, pokud prisel CMD LOGOUT
    static bool dispatch(ClientContext& client, LobbyManager& lm, const std::vector<std::string_view>& tokens,
                         bool& disconn);
};

#endif
