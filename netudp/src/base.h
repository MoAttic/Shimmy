/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_NETUDP_BASE_H
#define SHIMMY_NETUDP_BASE_H

#include "shimmy/netudp.h"

/*
 * Private seams of the UDP backend. Every number on the wire is little endian. A datagram starts
 * with its kind, the wire version and two zero bytes.
 *
 *   HELLO      client  u32 abi, nonce 16, zeros up to 1200 bytes
 *   CHALLENGE  host    u32 abi, nonce 16, cookie 16
 *   SHARE      client  u32 abi, nonce 16, cookie 16, u32 client id, CPace share 32
 *   ANSWER     host    u32 abi, nonce 16, u32 host id, CPace share 32
 *   PROOF      client  u32 host id, nonce 16, tag 64
 *   ACCEPT     host    u32 client id, nonce 16, tag 64
 *   REFUSE     host    u32 reason, nonce 16
 *   PLAIN      both    a connectionless payload
 *   SEALED     both    u32 receiver id, u64 counter, sealed frame, seal 16
 *
 * A sealed frame starts with its kind, its flags, two zero bytes and a u32 value.
 */

/** The datagram kinds. */
typedef enum NetudpKind {
    NETUDP_HELLO = 0xA1,
    NETUDP_CHALLENGE,
    NETUDP_SHARE,
    NETUDP_ANSWER,
    NETUDP_PROOF,
    NETUDP_ACCEPT,
    NETUDP_REFUSE,
    NETUDP_PLAIN,
    NETUDP_SEALED
} NetudpKind;

/** The sealed frame kinds. The first three equal the channel numbers. */
typedef enum NetudpFrameKind {
    NETUDP_FRAME_UNRELIABLE = MOTECH_NET_UNRELIABLE, /* value: send time in microseconds */
    NETUDP_FRAME_SEQUENCED = MOTECH_NET_SEQUENCED,   /* value: send time in microseconds */
    NETUDP_FRAME_RELIABLE = MOTECH_NET_RELIABLE,     /* value: chunk sequence */
    NETUDP_FRAME_ACK,                                /* value: next missing chunk, bit map */
    NETUDP_FRAME_PING,                               /* value: send time in microseconds */
    NETUDP_FRAME_PONG /* value: echoed time, u64 newest counter seen, u64 packets seen */
} NetudpFrameKind;

enum {
    NETUDP_WIRE_VERSION = 1,
    NETUDP_PREFIX_BYTES = 4,
    NETUDP_NONCE_BYTES = 16,
    NETUDP_SID_BYTES = NETUDP_NONCE_BYTES + MOTECH_NET_COOKIE_BYTES,
    NETUDP_KEY_BYTES = 32,
    NETUDP_TAG_BYTES = 64,
    NETUDP_ISK_BYTES = 64,
    NETUDP_SEAL_BYTES = 16,
    NETUDP_COUNTER_AT = 8,
    NETUDP_HEADER_BYTES = 16,
    NETUDP_FRAME_BYTES = 8,
    NETUDP_REPLAY_WORDS = 16,
    NETUDP_REPLAY_WINDOW = NETUDP_REPLAY_WORDS * 64,
    NETUDP_LIMIT_ADDRESS = 5, /* failed exchanges per address and minute */
    NETUDP_LIMIT_TOTAL = 30,  /* failed exchanges per minute */
    NETUDP_PENDING_MAX = 32,
    NETUDP_PENDING_PER_ADDRESS = 8,
    NETUDP_PEERS_MAX = 256,
    NETUDP_EVENTS_MAX = 1024,
    NETUDP_INBOX_CHUNKS = 256,
    NETUDP_ACK_BYTES = NETUDP_INBOX_CHUNKS / 8,
    NETUDP_MESSAGE_CHUNKS = (MOTECH_NET_MAX_MESSAGE_BYTES - 1) / MOTECH_NET_MAX_PAYLOAD_BYTES + 1,
    /* The receiver may hold one unfinished message below the first missing chunk. */
    NETUDP_WINDOW_MAX = 192,
    NETUDP_OUTBOX_CHUNKS = 8192,
    NETUDP_FLAG_LAST = 1, /* the last chunk of a message */
    NETUDP_FLAG_END = 2   /* the peer leaves, with a u32 code */
};

static_assert(NETUDP_HEADER_BYTES + NETUDP_FRAME_BYTES + NETUDP_SEAL_BYTES ==
              MOTECH_NET_OVERHEAD_BYTES);
static_assert(NETUDP_WINDOW_MAX + NETUDP_MESSAGE_CHUNKS < NETUDP_INBOX_CHUNKS);

static constexpr uint64_t NETUDP_NS_PER_MS = 1000000;
static constexpr uint64_t NETUDP_TIMEOUT_NS = 5000 * NETUDP_NS_PER_MS;

/** A view of bytes. */
typedef struct NetudpSpan {
    const uint8_t *data;
    size_t size;
} NetudpSpan;

/* ---- wire.c ---- */

/** Writes a u32 in little endian order. */
void netudp_put_u32(uint8_t *out, uint32_t value);
/** Writes a u64 in little endian order. */
void netudp_put_u64(uint8_t *out, uint64_t value);
/** Reads a little endian u32. */
uint32_t netudp_get_u32(const uint8_t *in);
/** Reads a little endian u64. */
uint64_t netudp_get_u64(const uint8_t *in);
/** Writes the kind, the wire version and the two zero bytes. */
void netudp_put_prefix(uint8_t *out, NetudpKind kind);

/* ---- socket_posix.c and socket_win32.c ---- */

/** One bound UDP socket. */
typedef struct NetudpSocket {
    intptr_t handle;
    uint32_t family; /* MoTechNetFamily, NONE when closed */
} NetudpSocket;

/** Starts the socket library of the system. */
int netudp_system_start(void);
/** Stops the socket library of the system. */
void netudp_system_stop(void);
/** Fills a buffer from the random source of the system. */
int netudp_random(void *out, size_t size);
/** Reads the monotonic clock. It is the clock_ns callback of the table and ignores its
 * argument. */
uint64_t netudp_clock_ns(void *self);
/** Opens a socket that never blocks, bound to a port of every local address of one family. */
int netudp_socket_open(NetudpSocket *socket, uint32_t family, uint16_t port);
/** Closes a socket. A closed socket is ignored. */
void netudp_socket_close(NetudpSocket *socket);
/** Reports the bound address. */
int netudp_socket_address(const NetudpSocket *socket, MoTechNetAddress *out);
/** Sends one datagram. Returns MOTECH_ERR_FULL when the system has no room. */
int netudp_socket_send(const NetudpSocket *socket, const MoTechNetAddress *to, NetudpSpan data);
/** Sends one datagram to every host on each local link. Returns MOTECH_ERR_NOT_FOUND without a
 * link. */
int netudp_socket_send_lan(const NetudpSocket *socket, uint16_t port, NetudpSpan data);
/** Takes one datagram of at most `capacity` bytes. Returns 0 when none waits. */
int netudp_socket_receive(const NetudpSocket *socket, uint8_t *out, size_t capacity,
                          MoTechNetAddress *from, size_t *size);

#endif
