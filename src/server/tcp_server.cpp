#include "../../include/server/tcp_server.hpp"
#include "../../include/policies/lru.hpp"
#include <algorithm>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sstream>
#include <vector>

/* Standard POSIX socket headers */
#include <arpa/inet.h>  /* inet_pton()                              */
#include <netinet/in.h> /* struct sockaddr_in                       */
#include <sys/epoll.h>  /* epoll_create1, epoll_ctl, epoll_wait     */
#include <sys/socket.h> /* socket(), bind(), listen(), accept()     */
#include <unistd.h>     /* close(), read(), write()                 */

/**
 * @file tcp_server.cpp
 * @brief VeloxKV TCP Server — single-threaded epoll event loop.
 *
 * Always build inside Docker (Linux). epoll is Linux-only.
 * epoll registers each fd once; epoll_wait returns only active events.
 * This scales to 10,000+ concurrent connections with a single thread.
 */

static VeloxKVServer *g_server_instance = nullptr;

/**
 * @brief Signal handler to stop the running server instance gracefully on SIGINT/SIGTERM.
 */
extern "C" void handle_termination_signal(int /*sig*/)
{
    if (g_server_instance)
    {
        g_server_instance->stop();
    }
}

VeloxKVServer::VeloxKVServer(uint16_t p, uint32_t cap)
    : server_socket(-1), port(p), running(false), capacity(cap), cache_initialized(false), active_connections(0)
{
    initialize(capacity);
    std::cout << "[INFO] Server configured on port " << port << " (capacity: " << capacity << ")\n";
}

VeloxKVServer::~VeloxKVServer()
{
    if (running)
    {
        stop();
    }
}

bool VeloxKVServer::initialize(uint32_t cap)
{
    capacity = cap > 0 ? cap : 10000;
    cache = std::make_unique<LRUCache<std::string, std::string>>(capacity);
    cache_initialized = true;
    return true;
}

std::vector<std::string> VeloxKVServer::parse_command(const std::string &line)
{
    std::vector<std::string> tokens;
    std::istringstream iss(line);
    std::string token;
    while (iss >> token)
    {
        tokens.push_back(token);
    }
    return tokens;
}

std::string VeloxKVServer::handle_init(const std::vector<std::string> &args)
{
    if (args.size() >= 2)
    {
        try
        {
            uint32_t cap = std::stoul(args.back());
            if (cap > 0)
            {
                initialize(cap);
            }
        }
        catch (...)
        {
        }
    }
    return "OK: Cache initialized (capacity: " + std::to_string(capacity) + ")";
}

std::string VeloxKVServer::handle_get(const std::string &key)
{
    auto value = cache->get(key);
    if (value)
    {
        return "VALUE " + *value;
    }
    return "nil";
}

std::string VeloxKVServer::handle_set(const std::string &args)
{
    auto tokens = parse_command(args);
    if (tokens.size() < 3)
    {
        return "ERROR: SET syntax is 'SET key value [expiration_seconds]'";
    }

    const std::string &key = tokens[1];
    const std::string &value = tokens[2];
    uint32_t expiration = 0;

    if (tokens.size() > 3)
    {
        try
        {
            expiration = std::stoul(tokens[3]);
        }
        catch (...)
        {
            return "ERROR: Expiration must be a positive integer.";
        }
    }

    cache->set(key, value, expiration);
    return "OK";
}

std::string VeloxKVServer::handle_del(const std::string &key)
{
    bool deleted = cache->remove(key);
    return deleted ? "1" : "0";
}

std::string VeloxKVServer::handle_flush()
{
    cache->clear();
    return "OK";
}

std::string VeloxKVServer::handle_stats()
{
    if (!cache_initialized || !cache)
    {
        return "ERROR: Cache not initialized";
    }
    uint64_t hits = cache->get_hits();
    uint64_t misses = cache->get_misses();
    uint64_t evictions = cache->get_evictions();
    double hit_rate = 0.0;
    if (hits + misses > 0)
    {
        hit_rate = (double)hits / (hits + misses) * 100.0;
    }

    std::string stats = "STATS:\r\n";
    stats += "  hits: " + std::to_string(hits) + "\r\n";
    stats += "  misses: " + std::to_string(misses) + "\r\n";
    stats += "  hit_rate: " + std::to_string(hit_rate) + "%\r\n";
    stats += "  evictions: " + std::to_string(evictions) + "\r\n";
    stats += "  active_connections: " + std::to_string(active_connections.load()) + "\r\n";
    return stats;
}

std::string VeloxKVServer::handle_info()
{
    std::string info = "# VeloxKV Server\r\n";
    info += "version: 0.2.0 (Non-blocking Event Loop)\r\n";
    info += "port: " + std::to_string(port) + "\r\n";
    info += "capacity: " + std::to_string(capacity) + "\r\n";
    info += "active_connections: " + std::to_string(active_connections.load()) + "\r\n";
    return info;
}

std::string VeloxKVServer::handle_quit()
{
    return "OK";
}

std::string VeloxKVServer::handle_help()
{
    return "Commands: INIT, GET, SET, DEL, STATS, INFO, HELP, QUIT";
}

std::string VeloxKVServer::process_command(const std::string &line)
{
    auto tokens = parse_command(line);
    if (tokens.empty())
    {
        return "ERROR: Empty command";
    }

    std::string cmd = tokens[0];
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::toupper);

    if (cmd == "INIT")
    {
        return handle_init(tokens);
    }

    if (!cache_initialized)
    {
        return "ERROR: Cache not initialized. Send INIT command first.";
    }

    if (cmd == "GET")
    {
        if (tokens.size() < 2)
            return "ERROR: GET requires a key";
        return handle_get(tokens[1]);
    }
    else if (cmd == "SET")
    {
        return handle_set(line);
    }
    else if (cmd == "DEL")
    {
        if (tokens.size() < 2)
            return "ERROR: DEL requires a key";
        return handle_del(tokens[1]);
    }
    else if (cmd == "FLUSH")
    {
        return handle_flush();
    }
    else if (cmd == "STATS")
    {
        return handle_stats();
    }
    else if (cmd == "INFO")
    {
        return handle_info();
    }
    else if (cmd == "HELP")
    {
        return handle_help();
    }
    else if (cmd == "QUIT" || cmd == "EXIT")
    {
        return handle_quit();
    }
    else
    {
        return "ERROR: Unknown command '" + cmd + "'. Type HELP for usage.";
    }
}

/**
 * @brief Marks a file descriptor as non-blocking.
 *
 * By default, recv()/accept() block (freeze the thread) until data/clients arrive.
 * Setting O_NONBLOCK makes them return immediately with -1 (errno = EAGAIN) if nothing is ready.
 */
void VeloxKVServer::set_nonblocking(int fd)
{
    /* fcntl() = "file control", used to inspect or modify fd flags.
       F_GETFL = read current status flags on this fd. */
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
    {
        /* F_SETFL = write updated flags; bitwise OR (|) adds O_NONBLOCK without removing existing flags. */
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

/**
 * @brief Accepts a pending client connection and registers it with epoll.
 */
void VeloxKVServer::accept_new_client()
{
    /* sockaddr_in holds the client's IPv4 address + port; accept() fills it in. */
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);

    /* ::accept() pops one pending connection from the listen queue and returns a new fd for that client.
       "::" forces calling the global C syscall, not any class method. */
    int client_fd = ::accept(server_socket, (struct sockaddr *)&client_addr, &client_len);
    if (client_fd < 0)
    {
        return;
    }

    set_nonblocking(client_fd);
    client_sessions[client_fd] = ClientSession{client_fd, ""};
    /* atomic::fetch_add increments safely without a mutex; memory_order_relaxed = no cross-thread ordering needed. */
    active_connections.fetch_add(1, std::memory_order_relaxed);

    /* Register this client fd with epoll.
       epoll_event.events = bitmask of events to watch (EPOLLIN = readable data).
       epoll_event.data.fd = user data returned back to us by epoll_wait() when ready.
       EPOLL_CTL_ADD = add this fd to the kernel's epoll watch list once. */
    struct epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = client_fd;
    epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &ev);
}

/**
 * @brief Deregisters a client from epoll, closes its socket, and cleans up session state.
 */
void VeloxKVServer::close_client(int client_fd)
{
    /* EPOLL_CTL_DEL removes client_fd from epoll BEFORE closing it.
       Always remove before close() so epoll doesn't hold a stale/reused fd. */
    epoll_ctl(epfd, EPOLL_CTL_DEL, client_fd, nullptr);
    ::close(client_fd); /* Releases the fd back to the OS kernel */
    client_sessions.erase(client_fd);
    if (active_connections.load() > 0)
    {
        active_connections.fetch_sub(1, std::memory_order_relaxed);
    }
}

/**
 * @brief Reads incoming bytes from a client, splits into lines, and executes commands.
 */
void VeloxKVServer::handle_client_data(int client_fd)
{
    char buffer[1024];
    /* ::recv() reads up to sizeof(buffer)-1 bytes from the socket.
       Returns >0 (bytes read), 0 (client closed connection cleanly), or -1 (error / EAGAIN). */
    ssize_t bytes_received = ::recv(client_fd, buffer, sizeof(buffer) - 1, 0);

    if (bytes_received <= 0)
    {
        close_client(client_fd);
        return;
    }

    buffer[bytes_received] = '\0';
    auto &session = client_sessions[client_fd];
    session.read_buffer += std::string(buffer, bytes_received);

    size_t pos = 0;
    while ((pos = session.read_buffer.find('\n')) != std::string::npos)
    {
        std::string line = session.read_buffer.substr(0, pos);
        session.read_buffer.erase(0, pos + 1);

        line.erase(line.find_last_not_of(" \n\r\t") + 1);

        if (line.empty())
        {
            continue;
        }

        std::string response = process_command(line);

        if (line == "QUIT" || line == "EXIT")
        {
            response = "OK\r\n";
            /* ::send() writes bytes to the client socket; ignore result on QUIT since we're closing anyway. */
            ::send(client_fd, response.c_str(), response.size(), 0);
            close_client(client_fd);
            return;
        }

        response += "\r\n> ";
        /* ::send() returns bytes sent, or -1 on error (client disconnected / kernel send buffer full).
           Close the client so we don't keep a dead fd in epoll. */
        if (::send(client_fd, response.c_str(), response.size(), 0) < 0)
        {
            close_client(client_fd);
            return;
        }
    }
}

/**
 * @brief Sets up the listening socket, initializes epoll, and runs the main event loop.
 */
bool VeloxKVServer::start()
{
    g_server_instance = this;
    /* std::signal() registers OS signal handlers so Ctrl+C (SIGINT) or `kill` (SIGTERM)
       triggers a clean shutdown instead of killing the process mid-loop. */
    std::signal(SIGINT, handle_termination_signal);
    std::signal(SIGTERM, handle_termination_signal);

    /* ── Socket setup ── */
    /* ::socket() asks the kernel for a new socket file descriptor:
       AF_INET = IPv4, SOCK_STREAM = TCP (reliable ordered byte stream), 0 = default protocol. */
    server_socket = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_socket < 0)
    {
        std::cerr << "[ERROR] Failed to create server socket.\n";
        return false;
    }

    /* ::setsockopt() configures socket options.
       SOL_SOCKET = socket-level option, SO_REUSEADDR = allow re-binding this port immediately
       after restart instead of waiting ~60s for the kernel's TIME_WAIT state to expire. */
    int opt = 1;
    if (::setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
    {
        std::cerr << "[ERROR] setsockopt SO_REUSEADDR failed.\n";
        ::close(server_socket);
        return false;
    }

    /* sockaddr_in specifies the IP and port to bind to.
       INADDR_ANY (0.0.0.0) = accept connections on all network interfaces.
       htons() = "host to network short", converts port to big-endian network byte order. */
    struct sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(port);

    /* ::bind() attaches the socket fd to the IP + port in server_addr. */
    if (::bind(server_socket, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0)
    {
        std::cerr << "[ERROR] Bind failed on port " << port << "\n";
        ::close(server_socket);
        return false;
    }

    /* ::listen() marks server_socket as passive (accepting incoming connections).
       128 = backlog: max queued connections waiting for accept(). */
    if (::listen(server_socket, 128) < 0)
    {
        std::cerr << "[ERROR] Listen failed.\n";
        ::close(server_socket);
        return false;
    }

    set_nonblocking(server_socket);
    client_sessions.clear();
    running = true;

    /* epoll_create1(0) creates an epoll instance in the kernel and returns its fd. */
    epfd = epoll_create1(0);
    if (epfd < 0)
    {
        std::cerr << "[ERROR] epoll_create1 failed.\n";
        ::close(server_socket);
        return false;
    }

    /* Register server_socket with epoll so epoll_wait() wakes up on new connections. */
    struct epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = server_socket;
    epoll_ctl(epfd, EPOLL_CTL_ADD, server_socket, &ev);

    std::cout << "[SERVER] VeloxKV listening on port " << port << " (epoll)\n";

    struct epoll_event events[MAX_EVENTS];

    while (running)
    {
        /* epoll_wait() sleeps until >=1 watched fd is ready, or 100ms timeout expires.
           Fills `events` with ONLY the active fds — O(1) regardless of total connections. */
        int n = epoll_wait(epfd, events, MAX_EVENTS, 100);

        if (n < 0)
        {
            /* EINTR means an OS signal (like SIGINT) interrupted epoll_wait; retry so `running` is checked. */
            if (errno == EINTR)
                continue;
            break;
        }

        if (n == 0)
        {
            /* Timeout (100ms elapsed with no client activity) — run active TTL sweep. */
            cache->purge_expired();
            continue;
        }

        for (int i = 0; i < n; i++)
        {
            int fd = events[i].data.fd;

            if (fd == server_socket)
                accept_new_client(); /* New client connecting */
            else
                handle_client_data(fd); /* Existing client sent data */
        }
    }

    ::close(epfd);
    stop();
    return true;
}

/**
 * @brief Stops the event loop and closes all open client and server sockets.
 */
void VeloxKVServer::stop()
{
    running = false;
    for (auto &[fd, _] : client_sessions)
        ::close(fd);
    ::close(server_socket);
    client_sessions.clear();
    server_socket = -1;
}
