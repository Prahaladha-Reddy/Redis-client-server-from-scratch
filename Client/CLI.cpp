#include "CLI.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include <readline/history.h>
#include <readline/readline.h>

static bool lineReady = false;
static std::string latestInput = "";

// readline callback when a full line is ready
static void handleLine(char* line) {
    if (!line) {
        latestInput = "exit";  // Ctrl+D means exit
        lineReady = true;
        return;
    }

    latestInput = std::string(line);

    if (!latestInput.empty()) {
        add_history(latestInput.c_str());
    }

    free(line);
    lineReady = true;
}

// Simple helper to trim whitespace
static std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\n\r\f\v");
    if (start == std::string::npos) return "";

    size_t end = s.find_last_not_of(" \t\n\r\f\v");
    return s.substr(start, end - start + 1);
}

void printHelp() {
    std::cout << "my_redis_cli 1.0.0\n"
              << "Usage:\n"
              << "      With arguments:            ./my_redis_cli -h <host> -p <port>\n"
              << "      Default Host (127.0.0.1):  ./my_redis_cli -p <port>\n"
              << "      Default Port (6379):       ./my_redis_cli -h <host>\n"
              << "      One-shot execution:        ./my_redis_cli <command> [arguments]\n"
              << "\n"
              << "Interactive Mode:\n"
              << "      ./my_redis_cli\n"
              << "      Type Redis commands directly.\n"
              << "\n"
              << "Commands:\n"
              << "      help    Show this help message\n"
              << "      quit    Exit CLI\n"
              << "      exit    Exit CLI\n"
              << "\n"
              << "Examples:\n"
              << "      ./my_redis_cli PING\n"
              << "      ./my_redis_cli SET mykey \"Hello World\"\n"
              << "      ./my_redis_cli GET mykey\n"
              << std::endl;
}

CLI::CLI(const std::string& host, int port)
    : host(host), port(port), redisClient(host, port) {}

void CLI::run(const std::vector<std::string>& commandArgs) {
    if (!redisClient.connectToServer()) {
        return;
    }

    // One-shot command mode
    if (!commandArgs.empty()) {
        executeCommand(commandArgs);
        redisClient.disconnect();
        return;
    }

    std::cout << "Connected to Redis at " << host << ":" << port << "\n";

    int sockfd = redisClient.getSocketFD();

    struct pollfd fds[2];

    fds[0].fd = STDIN_FILENO;
    fds[0].events = POLLIN;
    fds[0].revents = 0;

    fds[1].fd = sockfd;
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    std::string prompt = host + ":" + std::to_string(port) + "> ";

    bool readlineActive = true;
    rl_callback_handler_install(prompt.c_str(), handleLine);

    while (true) {
        int ret = poll(fds, 2, -1);

        if (ret < 0) {
            perror("(Error) Poll failed");
            break;
        }

        // Redis connection problem
        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
            std::cout << "\nRedis connection lost. Exiting...\n";
            break;
        }

        // IMPORTANT:
        // This is what lets readline actually receive your keyboard input.
        if (fds[0].revents & POLLIN) {
            rl_callback_read_char();
        }

        // Full line is ready after user pressed Enter
        if (lineReady) {
            std::string line = trim(latestInput);
            latestInput.clear();
            lineReady = false;

            if (line == "quit" || line == "exit") {
                std::cout << "Goodbye.\n";
                break;
            }

            if (line == "help") {
                printHelp();
                continue;
            }

            if (line.empty()) {
                continue;
            }

            std::vector<std::string> args = CommandHandler::splitArgs(line);

            if (args.empty()) {
                continue;
            }

            std::string firstArg = args[0];
            std::transform(firstArg.begin(), firstArg.end(), firstArg.begin(), ::toupper);

            if (firstArg == "SUBSCRIBE" || firstArg == "PSUBSCRIBE") {
                handleSubscription(args);
                rl_callback_handler_install(prompt.c_str(), handleLine);
                readlineActive = true;
                continue;
            }

            std::string command = CommandHandler::buildRESPcommand(args);

            if (!redisClient.sendCommand(command)) {
                std::cerr << "(Error) Failed to send command.\n";
                break;
            }

            try {
                std::string response = ResponseParser::parseResponse(redisClient.getSocketFD());
                std::cout << response << "\n";
            } catch (const std::exception& e) {
                std::cerr << "(Error) Failed to parse response: " << e.what() << "\n";
                break;
            } catch (...) {
                std::cerr << "(Error) Unknown error during response parsing.\n";
                break;
            }
        }
    }

    if (readlineActive) {
        rl_callback_handler_remove();
    }

    redisClient.disconnect();
}

void CLI::executeCommand(const std::vector<std::string>& args) {
    if (args.empty()) return;

    std::string command = CommandHandler::buildRESPcommand(args);

    if (!redisClient.sendCommand(command)) {
        std::cerr << "(Error) Failed to send command.\n";
        return;
    }

    try {
        std::string response = ResponseParser::parseResponse(redisClient.getSocketFD());
        std::cout << response << "\n";
    } catch (const std::exception& e) {
        std::cerr << "(Error) Failed to parse response: " << e.what() << "\n";
        std::cerr << "Redis server might have disconnected.\n";
    } catch (...) {
        std::cerr << "(Error) Unknown error during response parsing.\n";
    }
}

// Handles Redis SUBSCRIBE / PSUBSCRIBE mode
void CLI::handleSubscription(const std::vector<std::string>& args) {
    std::string command = CommandHandler::buildRESPcommand(args);

    if (!redisClient.sendCommand(command)) {
        std::cerr << "(Error) Failed to send SUBSCRIBE command.\n";
        return;
    }

    std::cout << "(Subscribed) Type 'exit' or 'quit' to leave subscription mode.\n";

    int sockfd = redisClient.getSocketFD();

    struct pollfd fds[2];

    fds[0].fd = STDIN_FILENO;
    fds[0].events = POLLIN;
    fds[0].revents = 0;

    fds[1].fd = sockfd;
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    lineReady = false;
    latestInput.clear();

    rl_callback_handler_remove();
    rl_callback_handler_install("(subscription)> ", handleLine);

    bool inSubscription = true;

    while (inSubscription) {
        int ret = poll(fds, 2, -1);

        if (ret < 0) {
            perror("(Error) Poll failed");
            break;
        }

        if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
            std::cout << "\nRedis connection lost. Exiting subscription mode...\n";
            break;
        }

        // Redis message available
        if (fds[1].revents & POLLIN) {
            try {
                std::string message = ResponseParser::parseResponse(sockfd);
                std::cout << "\n" << message << "\n";
                rl_forced_update_display();
            } catch (const std::exception& e) {
                std::cerr << "(Error) Failed to parse pub/sub message: " << e.what() << "\n";
                break;
            } catch (...) {
                std::cerr << "(Error) Unknown error during pub/sub parsing.\n";
                break;
            }
        }

        // User typed something
        if (fds[0].revents & POLLIN) {
            rl_callback_read_char();
        }

        if (lineReady) {
            std::string input = trim(latestInput);
            latestInput.clear();
            lineReady = false;

            if (input == "exit" || input == "quit") {
                std::vector<std::string> unsubCmd = {"UNSUBSCRIBE"};
                std::string unsubCommand = CommandHandler::buildRESPcommand(unsubCmd);
                redisClient.sendCommand(unsubCommand);

                inSubscription = false;
            } else if (!input.empty()) {
                std::cout << "(Info) Type 'exit' or 'quit' to leave subscription mode.\n";
            }
        }
    }

    rl_callback_handler_remove();
    std::cout << "(Exited subscription mode)\n";
}