cmake_minimum_required(VERSION 3.28.3)
project(ups_ships_server)

set(CMAKE_CXX_STANDARD 20)

include_directories(include)

add_executable(ups_ships_server src/main.cpp
        include/ServerConfig.h
        include/TCPServer.h
        src/TCPServer.cpp
        include/Protocol.h
        include/ClientContext.h
        include/ProtocolHandler.h
        src/ProtocolHandler.cpp
        include/LobbyManager.h
        src/LobbyManager.cpp
        include/CommandExec.h
        src/CommandExec.cpp
        src/GameRoom.cpp
        include/GameRoom.h)
