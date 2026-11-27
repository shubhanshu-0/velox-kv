# VeloxKV

A fast, lightweight in-memory key-value store with RESP2 protocol support (`redis-cli` compatible).

```mermaid
flowchart LR
    C["Client (redis-cli / nc / SDK)"] -->|"TCP :6380"| S["VeloxKV Server (epoll)"]
    S -->|"accept"| A["Non-blocking Socket Handler"]
    S -->|"read"| H["RESP2 / Plain-Text Parser"]
    S -->|"100ms idle tick"| P["Active TTL Sweep"]
    H -->|"SET / GET / DEL / FLUSH"| L["LRU Cache (Hash Map + Doubly Linked List)"]
    L -->|"TTL"| E["Sorted Expiration Tracker"]
```

## Design Highlights

- **Single-threaded `epoll` event loop:** Handles concurrent connections with O(1) active-event wakeup and zero locking overhead on the hot path.
- **O(1) LRU eviction:** Constant-time `GET`, `SET`, and eviction via a hash map + doubly linked list.
- **Hybrid TTL expiration:** Lazy expiry check on `GET` paired with a 100ms active sweep during event-loop idle ticks.
- **RESP2 + Plain Text:** Compatible with `redis-cli`, `redis-benchmark`, and standard Redis clients, with a plain-text fallback for `nc` / `telnet`.

## Benchmarks vs Redis

Measured on Linux using `redis-benchmark` under identical conditions:

| Workload | Op | VeloxKV | Redis |
|---|---|---|---|
| Baseline (`50k` reqs, `50` clients) | SET | 91,075 req/s (`0.343 ms` p50) | 98,814 req/s (`0.351 ms` p50) |
| | GET | 89,928 req/s (`0.343 ms` p50) | 100,402 req/s (`0.335 ms` p50) |
| 1KB Payload (`100k` reqs, `50` clients) | SET | 98,717 req/s (`0.343 ms` p50) | 99,900 req/s (`0.343 ms` p50) |
| | GET | 71,788 req/s (`0.399 ms` p50) | 95,511 req/s (`0.351 ms` p50) |
| High Concurrency (`100k` reqs, `500` clients, 4-run avg) | SET | ~90,554 req/s (peak 108,108) | ~88,080 req/s (peak 96,061) |
| | GET | ~82,818 req/s (peak 103,093) | ~86,057 req/s (peak 95,694) |

## Quick Start

Run with Docker:
```bash
docker compose up -d
```

Or build from source on Linux:
```bash
make velox-kv-server
./velox-kv-server --port 6380 --capacity 10000
```

Connect using `redis-cli`:
```bash
redis-cli -p 6380 PING
redis-cli -p 6380 SET user:1 alice EX 60
redis-cli -p 6380 GET user:1
redis-cli -p 6380 DEL user:1
```

Or plain text with `nc`:
```bash
nc <host> 6380
SET hello world 30
GET hello
STATS
FLUSH
```

## Commands

| Command | Syntax | Description |
|---|---|---|
| `PING` | `PING [message]` | Returns `PONG` or echoes `message` |
| `SET` | `SET key value [EX seconds]` | Stores key-value with optional TTL |
| `GET` | `GET key` | Fetches value (`nil` if missing or expired) |
| `DEL` | `DEL key` | Deletes key (`1` or `0`) |
| `EXISTS` | `EXISTS key` | Checks if key exists (`1` or `0`) |
| `FLUSH` / `FLUSHALL` | `FLUSH` | Clears all keys |
| `STATS` | `STATS` | Hit/miss counts, hit rate, evictions, active connections |
| `INFO` | `INFO` | Server version, port, capacity, active connections |
| `QUIT` | `QUIT` | Closes the connection |