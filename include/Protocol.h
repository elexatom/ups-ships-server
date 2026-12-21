//
// Tomas Elexa
//

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <array>
#include <charconv>
#include <string>
#include <string_view>

namespace Protocol {
    // kazda zprava (v obou smerech) zacina timto retezcem, napr. "LODE CMD LOGIN Alice\r\n"
    // radek bez magic = cizi data -> odesilatel je okamzite odpojen
    constexpr std::string_view MAGIC = "LODE";
    constexpr std::string_view DLM = "\r\n"; // server posila \r\n, od klienta staci i samotne \n
    constexpr size_t MAX_MSG_LEN = 2048; // delsi neukoncena zprava = nesmysl -> odpojeni

    constexpr int CLIENT_TIMEOUT_SEC = 10; // tak dlouho bez dat (klient pinguje kazde 3 s) = spojeni je mrtve
    constexpr int RECONNECT_TIMEOUT_SEC = 60; // tak dlouho hra ceka na navrat odpojeneho hrace

    constexpr int BOARD_SIZE = 10;
    constexpr int FLEET_SIZE = 9; // lode 4, 3, 3, 2, 2, 2, 2, 1, 1
    constexpr std::array<int, 5> SHIPS_OF_LENGTH = {0, 2, 4, 2, 1}; // index = delka lode -> pocet lodi

    // zpravy odesilane serverem (magic se pridava az pri odeslani)
    namespace SToC {
        constexpr std::string_view ACK_CONNECTION   = "CMD ACK CONNECTION\r\n";
        constexpr std::string_view REJECT_FULL      = "CMD REJECT FULL\r\n";
        constexpr std::string_view ACK_PONG         = "ACK PONG\r\n";
        constexpr std::string_view ACK_LOGOUT       = "ACK LOGOUT\r\n";
        constexpr std::string_view ACK_ROOM_LEFT    = "ACK LEFT\r\n";
        constexpr std::string_view ACK_LOGIN        = "ACK LOGIN";         // + nick
        constexpr std::string_view ACK_ROOMS        = "ACK ROOMS";         // + pocet a seznam id:nazev:hracu/2
        constexpr std::string_view ACK_JOIN         = "ACK ROOM_JOINED";   // + id mistnosti
        constexpr std::string_view ACK_SHIPS_OK     = "ACK SHIPS_OK\r\n";
        constexpr std::string_view ACK_FIRE_RES     = "ACK FIRE_RES";      // + x y HIT|MISS|SUNK
        constexpr std::string_view ACK_RECONNECT    = "ACK RECONNECT\r\n"; // odpoved na LOGIN hrace, ktery se vraci do hry

        constexpr std::string_view EVT_GAME_START   = "EVT GAME_START";    // + nick soupere
        constexpr std::string_view EVT_TURN         = "EVT TURN";          // + nick hrace na tahu
        constexpr std::string_view EVT_OPP_FIRED    = "EVT OPP_FIRED";     // + x y HIT|MISS|SUNK
        constexpr std::string_view EVT_GAME_OVER    = "EVT GAME_OVER";     // + nick viteze
        constexpr std::string_view EVT_OPP_DISC     = "EVT OPP_DISCONNECTED\r\n";
        constexpr std::string_view EVT_GAME_ABORT   = "EVT GAME_ABORTED\r\n";
        constexpr std::string_view EVT_OPP_RECON    = "EVT OPP_RECONNECTED\r\n";
        constexpr std::string_view EVT_SYNC_STATE   = "EVT SYNC_STATE";    // + faze, souper, na tahu, moje pole, pole soupere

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
        constexpr std::string_view ERR_ALREADY_SHOT = "ERR ALREADY_FIRED\r\n";
        constexpr std::string_view ERR_PAUSED       = "ERR GAME_PAUSED\r\n";
    }

    // prikazy od klienta: "<MAGIC> CMD <OPCODE> [parametry]"
    namespace OpCode {
        constexpr std::string_view PREFIX       = "CMD";
        constexpr std::string_view LOGIN        = "LOGIN";
        constexpr std::string_view LOGOUT       = "LOGOUT";
        constexpr std::string_view PING         = "PING";
        constexpr std::string_view LIST_ROOMS   = "LIST_ROOMS";
        constexpr std::string_view CREATE_ROOM  = "CREATE_ROOM";
        constexpr std::string_view JOIN_ROOM    = "JOIN_ROOM";
        constexpr std::string_view LEAVE_ROOM   = "LEAVE_ROOM";
        constexpr std::string_view PLACE_SHIPS  = "PLACE_SHIPS";
        constexpr std::string_view FIRE         = "FIRE";
    }

    // prevod na cislo, cely retezec musi byt cislo
    inline bool parseInt(std::string_view text, int& out) {
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
        return ec == std::errc() && ptr == text.data() + text.size();
    }

    // zprava tak, jak jde na sit: "<MAGIC> <msg>"
    inline std::string withMagic(std::string_view msg) {
        std::string out(MAGIC);
        out += ' ';
        out += msg;
        return out;
    }
}

#endif
