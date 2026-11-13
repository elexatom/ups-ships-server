//
// Tomas Elexa
//

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <string_view>

namespace Protocol {
    constexpr std::string_view DLM = "\r\n";

    // definice zprav odesilanych sereverem
    namespace SToC {
        constexpr std::string_view ACK_CONNECTION   = "CMD ACK CONNECTION\r\n";
        constexpr std::string_view REJECT_FULL      = "CMD REJECT FULL\r\n";
        constexpr std::string_view ACK_PONG         = "ACK PONG\r\n";
        constexpr std::string_view ACK_LOGOUT       = "ACK LOGOUT\r\n";         // OK
        constexpr std::string_view ACK_ROOM_LEFT    = "ACK LEFT\r\n";           // OK
        constexpr std::string_view ACK_LOGIN        = "ACK LOGIN";              // OK
        constexpr std::string_view ACK_ROOMS        = "ACK ROOMS";              // OK
        constexpr std::string_view ACK_JOIN         = "ACK ROOM_JOINED";        // OK
        constexpr std::string_view ACK_SHIPS_OK     = "ACK SHIPS_OK\r\n";
        constexpr std::string_view ACK_FIRE_RES     = "ACK FIRE_RES";
        constexpr std::string_view ACK_RECONNECT    = "ACK RECONNECT\r\n";      // OK


        constexpr std::string_view EVT_GAME_START   = "EVT GAME_START";
        constexpr std::string_view EVT_TURN         = "EVT TURN";
        constexpr std::string_view EVT_OPP_FIRED    = "EVT OPP_FIRED";
        constexpr std::string_view EVT_GAME_OVER    = "EVT GAME_OVER";
        constexpr std::string_view EVT_OPP_DISC     = "EVT OPP_DISCONNECTED\r\n";
        constexpr std::string_view EVT_GAME_ABORT   = "EVT GAME_ABORTED\r\n";
        constexpr std::string_view EVT_OPP_RECON    = "EVT OPP_RECONNECTED\r\n";
        constexpr std::string_view EVT_SYNC_STATE   = "EVT SYNC_STATE";


        // chybove hlasky
        constexpr std::string_view ERR_SYNTAX       = "ERR SYNTAX_INVALID\r\n";
        constexpr std::string_view ERR_BAD_STATE    = "ERR INVALID_STATE\r\n";
        constexpr std::string_view ERR_NICK_TAKEN   = "ERR NICK_TAKEN\r\n";
        constexpr std::string_view ERR_NICK_FORMAT  = "ERR INVALID_NICK\r\n";
        constexpr std::string_view ERR_ROOM_FULL    = "ERR ROOM_FULL\r\n";
        constexpr std::string_view ERR_ROOM_LIMIT   = "ERR ROOM_LIMIT_REACHED\r\n";
        constexpr std::string_view ERR_ROOM_UNKNOWN = "ERR ROOM_NOT_FOUND\r\n";
        constexpr std::string_view ERR_SHIPS_FAIL   = "ERR INVALID_PLACEMENT\r\n";
        constexpr std::string_view ERR_BOUNDS       = "ERR OUT_OF_BOUNDS\r\n";
        constexpr std::string_view ERR_NO_SESSION   = "ERR NO_SESSION\r\n";

    }

    // definice prefixu nebo zprav od klienta
    namespace OpCode {
        constexpr std::string_view PREFIX       = "CMD";
        constexpr std::string_view LOGIN        = "LOGIN";          // OK
        constexpr std::string_view LOGOUT       = "LOGOUT";         // OK
        constexpr std::string_view PING         = "PING";
        constexpr std::string_view LIST_ROOMS   = "LIST_ROOMS";     // OK
        constexpr std::string_view CREATE_ROOM  = "CREATE_ROOM";    // OK
        constexpr std::string_view JOIN_ROOM    = "JOIN_ROOM";      // OK
        constexpr std::string_view LEAVE_ROOM   = "LEAVE_ROOM";     // OK
        constexpr std::string_view RECONNECT    = "RECONNECT";
        constexpr std::string_view PLACE_SHIPS  = "PLACE_SHIPS";
        constexpr std::string_view FIRE         = "FIRE";
    }
}

#endif
