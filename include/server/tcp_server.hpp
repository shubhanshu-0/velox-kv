#pragma once
#include "../policies/lru.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <sys/epoll.h>  /* epoll_create1, epoll_ctl, epoll_wait — Linux only. Build inside Docker. */
#include <unordered_map>
#include <vector>

/**
 * @file tcp_server.hpp
 * @brief VeloxKV TCP Server — single-threaded epoll event loop (Linux).
 *
 * epoll() is Linux-specific. Always build and run inside the Docker container.
 * epoll advantage over poll(): kernel maintains the watch list internally.
 * epoll_wait() returns only ACTIVE events — O(1) per event regardless of
 * total connected clients.
 *
 * Protocol: Simple text commands
 * Commands: GET, SET [EX seconds], DEL, FLUSH, STATS, INFO, HELP, QUIT
 */

struct ClientSession
{
    int socket_fd;
    std::string read_buffer;
};

class VeloxKVServer
{
public:
    VeloxKVServer(uint16_t port, uint32_t capacity = 10000);
    ~VeloxKVServer();

    bool initialize(uint32_t capacity);
    bool start();
    void stop();
    bool is_running() const { return running; }

private:
    int server_socket;
    uint16_t port;
    std::atomic<bool> running;

    std::unique_ptr<Cache<std::string, std::string>> cache;
    uint32_t capacity;
    bool cache_initialized;

    std::atomic<uint32_t> active_connections{0};

    int epfd;                          /* epoll instance fd                    */
    static constexpr int MAX_EVENTS = 64; /* max events returned per epoll_wait */

    std::unordered_map<int, ClientSession> client_sessions;

    void set_nonblocking(int fd);
    void accept_new_client();
    void handle_client_data(int client_fd);
    void close_client(int client_fd);

    std::string process_command(const std::string &command);
    std::string execute_command(const std::vector<std::string> &tokens, bool is_resp);

    /* Parses one complete RESP2 array (*N\r\n$len\r\narg\r\n...) from buffer.
       Returns: 1 = parsed & consumed, 0 = need more bytes, -1 = malformed. */
    int parse_resp2(std::string &buffer, std::vector<std::string> &tokens);

    std::string handle_init(const std::vector<std::string> &args);
    std::string handle_get(const std::string &key, bool is_resp);
    std::string handle_set(const std::vector<std::string> &tokens, bool is_resp);
    std::string handle_del(const std::string &key, bool is_resp);
    std::string handle_exists(const std::string &key, bool is_resp);
    std::string handle_flush(bool is_resp);
    std::string handle_stats();
    std::string handle_info();
    std::string handle_quit();
    std::string handle_help();

    std::vector<std::string> parse_command(const std::string &line);
};
