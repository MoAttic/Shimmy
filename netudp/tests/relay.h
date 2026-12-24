/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_NETUDP_RELAY_H
#define SHIMMY_NETUDP_RELAY_H

#include "check.h"
#include "internal.h"

#include <time.h>

/*
 * A relay between one client and one host over real sockets. It drops, repeats and reorders
 * datagrams, and it keeps copies for replay and tamper tests.
 */

enum { RELAY_HISTORY = 256, RELAY_PERCENT = 100 };

/** One stored datagram. */
typedef struct RelayCopy {
    uint8_t bytes[MOTECH_NET_MAX_PACKET_BYTES];
    size_t size;
} RelayCopy;

/** The relay with its fault odds in percent. */
typedef struct Relay {
    NetudpSocket face; /* toward the client */
    NetudpSocket back; /* toward the host */
    MoTechNetAddress client;
    MoTechNetAddress host;
    uint32_t random;
    uint32_t loss;
    uint32_t repeat;
    uint32_t reorder;
    bool capture;                     /* client datagrams are stored and not passed on */
    RelayCopy history[RELAY_HISTORY]; /* the newest client datagrams */
    uint32_t history_count;
    RelayCopy held[2]; /* a reordered datagram for each direction */
} Relay;

/** Waits in real time. */
static inline void pause_ns(uint64_t elapsed_ns) {
    struct timespec wait = {(time_t)(elapsed_ns / 1000000000u), (long)(elapsed_ns % 1000000000u)};
    (void)nanosleep(&wait, nullptr);
}

/** The local machine at a port. */
static inline MoTechNetAddress local_host(uint32_t family, uint16_t port) {
    MoTechNetAddress address = {.family = (uint8_t)family, .port = port};
    if (family == MOTECH_NET_FAMILY_IPV6) {
        address.bytes[15] = 1;
    } else {
        address.bytes[0] = 127;
        address.bytes[3] = 1;
    }
    return address;
}

/** Finds a port that is free in both families. */
static inline uint16_t free_port(void) {
    for (int i = 0; i < 100; i++) {
        NetudpSocket first = {0};
        NetudpSocket second = {0};
        MoTechNetAddress address = {0};
        bool found = netudp_socket_open(&first, MOTECH_NET_FAMILY_IPV4, 0) == MOTECH_OK &&
                     netudp_socket_address(&first, &address) == MOTECH_OK &&
                     netudp_socket_open(&second, MOTECH_NET_FAMILY_IPV6, address.port) == MOTECH_OK;
        netudp_socket_close(&first);
        netudp_socket_close(&second);
        if (found) {
            return address.port;
        }
    }
    return 0;
}

/** Opens a relay to a host port on this machine and returns the port for the client. */
static inline uint16_t relay_open(Relay *relay, uint16_t host_port) {
    MoTechNetAddress face = {0};
    relay->random = 12345;
    relay->host = local_host(MOTECH_NET_FAMILY_IPV4, host_port);
    CHECK(netudp_socket_open(&relay->face, MOTECH_NET_FAMILY_IPV4, 0) == MOTECH_OK);
    CHECK(netudp_socket_open(&relay->back, MOTECH_NET_FAMILY_IPV4, 0) == MOTECH_OK);
    CHECK(netudp_socket_address(&relay->face, &face) == MOTECH_OK);
    return face.port;
}

/** Closes both sockets of a relay. */
static inline void relay_close(Relay *relay) {
    netudp_socket_close(&relay->face);
    netudp_socket_close(&relay->back);
}

/** Sends one datagram on toward its target. */
static inline void relay_send(const Relay *relay, bool to_host, const RelayCopy *copy) {
    const NetudpSocket *from = to_host ? &relay->back : &relay->face;
    (void)netudp_socket_send(from, to_host ? &relay->host : &relay->client,
                             (NetudpSpan){copy->bytes, copy->size});
}

/** Draws true with odds in percent. */
static inline bool relay_draw(Relay *relay, uint32_t odds) {
    relay->random = relay->random * 1664525u + 1013904223u;
    return (relay->random >> 16) % RELAY_PERCENT < odds;
}

/** Passes one datagram through the faults. */
static inline void relay_pass(Relay *relay, bool to_host, const RelayCopy *copy) {
    if (relay_draw(relay, relay->loss)) {
        return;
    }
    RelayCopy *held = &relay->held[to_host ? 1 : 0];
    if (held->size == 0 && relay_draw(relay, relay->reorder)) {
        *held = *copy;
        return;
    }
    relay_send(relay, to_host, copy);
    if (relay_draw(relay, relay->repeat)) {
        relay_send(relay, to_host, copy);
    }
    if (held->size > 0) {
        relay_send(relay, to_host, held);
        held->size = 0;
    }
}

/** Moves every waiting datagram in both directions. */
static inline void relay_pump(Relay *relay) {
    RelayCopy copy;
    MoTechNetAddress from;
    while (netudp_socket_receive(&relay->face, copy.bytes, sizeof(copy.bytes), &from, &copy.size) ==
           1) {
        relay->client = from;
        relay->history[relay->history_count % RELAY_HISTORY] = copy;
        relay->history_count++;
        if (!relay->capture) {
            relay_pass(relay, true, &copy);
        }
    }
    while (netudp_socket_receive(&relay->back, copy.bytes, sizeof(copy.bytes), &from, &copy.size) ==
           1) {
        relay_pass(relay, false, &copy);
    }
}

#endif
