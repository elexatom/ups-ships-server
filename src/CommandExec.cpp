//
// Created by elexa on 10/19/2026.
//

#include "CommandExec.h"
#include "Protocol.h"

#include <charconv>

bool CommandExec::dispatch(ClientContext& client, LobbyManager& lm, const std::vector<std::string_view>& tokens,
                           bool& disconn) {
    disconn = false;

    // CMD <OPCODE>
    if (tokens.size() < 2 || tokens[0] != Protocol::OpCode::PREFIX) {
        client.sendReply(Protocol::SToC::ERR_SYNTAX);
        return false;
    }

    std::string_view op = tokens[1];

    if (op == Protocol::OpCode::PING && tokens.size() == 2) {
        client.sendReply(Protocol::SToC::ACK_PONG);
        return true;
    }

    switch (client.state) {
        case SessionState::CONNECTED: {
            if (op == Protocol::OpCode::LOGIN && tokens.size() == 3) {
                return lm.loginClient(client, tokens[2]);
            }
            if (op == Protocol::OpCode::RECONNECT && tokens.size() == 3) {
                return lm.reconnectClient(client, tokens[2]);
            }
            client.sendReply(Protocol::SToC::ERR_BAD_STATE);
            return false;
        }

        case SessionState::IN_LOBBY: {
            if (op == Protocol::OpCode::LIST_ROOMS && tokens.size() == 2) {
                lm.sendRoomList(client);
                return true;
            }
            if (op == Protocol::OpCode::CREATE_ROOM && tokens.size() == 3) {
                return lm.createRoom(client, tokens[2]);
            }
            if (op == Protocol::OpCode::JOIN_ROOM && tokens.size() == 3) {
                int roomId = -1;
                auto [ptr, ec] = std::from_chars(tokens[2].data(), tokens[2].data() + tokens[2].size(), roomId);
                if (ec != std::errc() || roomId <= 0) {
                    client.sendReply(Protocol::SToC::ERR_SYNTAX);
                    return false; // nesmysl misto roomId
                }
                return lm.joinRoom(client, roomId);
            }
            if (op == Protocol::OpCode::LOGOUT && tokens.size() == 2) {
                client.sendReply(Protocol::SToC::ACK_LOGOUT);
                disconn = true;
                return true;
            }
            client.sendReply(Protocol::SToC::ERR_BAD_STATE);
            return false;
        }

        case SessionState::WAITING_IN_ROOM:
            if (op == Protocol::OpCode::LEAVE_ROOM && tokens.size() == 2) {
                return lm.leaveRoom(client);
            }
            client.sendReply(Protocol::SToC::ERR_BAD_STATE);
            return false;

        case SessionState::IN_GAME: {
            return true;
        }
    }

    return false;
}
