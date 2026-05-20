#include "CLI.h"

CLI::CLI(const std::string &host , int port):redisclient(host,port){}

void CLI::run(){
    if (!redisclient.connectToServer()){
        std::cerr << "Failed to connect to Redis server" << std::endl;
        return;
    }
    std::cout << "Connected to Redis server at " ;
}