# ── Stage 1: Build ──────────────────────────────────────────────────────────
FROM debian:bookworm AS builder

RUN apt-get update && apt-get install -y \
    g++ \
    make \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY . .

RUN make clean && make velox-kv-server

# ── Stage 2: Runtime ────────────────────────────────────────────────────────
# No compiler, only the binary.
FROM debian:bookworm-slim

WORKDIR /app
COPY --from=builder /app/velox-kv-server .

EXPOSE 6380

CMD ["./velox-kv-server", "--port", "6380", "--capacity", "10000"]
