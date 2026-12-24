/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include "monocypher.h"

#include <stdlib.h>
#include <string.h>

enum {
    END_BYTES = 4,
    SOCKET_COUNT = 2,
    RESERVED_AT = 2, /* two zero bytes of the prefix */
    JOIN_EVENTS_MAX = NETUDP_EVENTS_MAX / 2,
    LINK_LOCAL_FIRST = 0xFE,
    LINK_LOCAL_SECOND = 0x80,
    LINK_LOCAL_MASK = 0xC0,
    MULTICAST_FIRST = 0xFF
};

static constexpr uint64_t SERVICE_NS = 5 * NETUDP_NS_PER_MS;
static constexpr uint64_t NS_PER_US = 1000;

static_assert(sizeof(((ShimmyNetUdp *)nullptr)->sockets) == SOCKET_COUNT * sizeof(NetudpSocket));

/** Checks the passphrase settings of a config. */
static bool secret_valid(const MoTechNetConfig *config) {
    if ((config->options & MOTECH_NET_OPTION_OPEN_MATCH) != 0u) {
        return config->passphrase == nullptr && config->passphrase_size == 0;
    }
    return config->passphrase != nullptr &&
           config->passphrase_size >= MOTECH_NET_PASSPHRASE_MIN_BYTES &&
           config->passphrase_size <= MOTECH_NET_PASSPHRASE_MAX_BYTES;
}

/** Checks a whole config. */
static int config_check(const MoTechNetConfig *config) {
    if (config == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    int rc =
        motech_table_check(&config->table, MOTECH_TABLE_BYTES_THROUGH(MoTechNetConfig, passphrase));
    if (rc != MOTECH_OK) {
        return rc;
    }
    uint32_t families = MOTECH_NET_OPTION_IPV4 | MOTECH_NET_OPTION_IPV6;
    uint32_t known = families | MOTECH_NET_OPTION_OPEN_MATCH;
    bool host = config->role == MOTECH_NET_HOST;
    bool role_ok = host ? config->port != 0 : config->role == MOTECH_NET_CLIENT;
    bool options_ok = (config->options & families) != 0u && (config->options & ~known) == 0u;
    bool peers_ok = config->max_peers >= 1 && config->max_peers <= NETUDP_PEERS_MAX;
    bool valid = role_ok && options_ok && peers_ok && secret_valid(config);
    return valid ? MOTECH_OK : MOTECH_ERR_INVALID;
}

/** Closes the sockets, wipes every secret and frees every peer. */
static void udp_close(void *self) {
    ShimmyNetUdp *net = self;
    if (!net->open) {
        return;
    }
    while (net->peers != nullptr) {
        netudp_peer_remove(net, net->peers);
    }
    netudp_host_reset(net);
    for (uint32_t i = 0; i < SOCKET_COUNT; i++) {
        netudp_socket_close(&net->sockets[i]);
    }
    netudp_system_stop();
    uint32_t last_id = net->last_id;
    crypto_wipe(net, sizeof(*net));
    net->last_id = last_id; /* an id of an earlier open never returns */
}

/** Opens one socket for each family in the options. */
static int open_sockets(ShimmyNetUdp *net, const MoTechNetConfig *config) {
    int rc = MOTECH_OK;
    if ((config->options & MOTECH_NET_OPTION_IPV4) != 0u) {
        rc = netudp_socket_open(&net->sockets[0], MOTECH_NET_FAMILY_IPV4, config->port);
    }
    if (rc == MOTECH_OK && (config->options & MOTECH_NET_OPTION_IPV6) != 0u) {
        rc = netudp_socket_open(&net->sockets[1], MOTECH_NET_FAMILY_IPV6, config->port);
    }
    return rc;
}

/** Opens the transport in the role of the config. */
static int udp_open(void *self, const MoTechNetConfig *config) {
    ShimmyNetUdp *net = self;
    int rc = config_check(config);
    if (rc != MOTECH_OK) {
        return rc;
    }
    if (net->open) {
        return MOTECH_ERR_EXISTS;
    }
    rc = netudp_system_start();
    if (rc != MOTECH_OK) {
        return rc;
    }
    net->open = true;
    net->host = config->role == MOTECH_NET_HOST;
    net->max_peers = config->max_peers;
    rc = netudp_random(net->cookie_secret, sizeof(net->cookie_secret));
    rc = rc == MOTECH_OK ? open_sockets(net, config) : rc;
    if (rc != MOTECH_OK) {
        udp_close(net);
        return rc;
    }
    net->passphrase_size = config->passphrase_size;
    if (config->passphrase_size > 0) {
        memcpy(net->passphrase, config->passphrase, config->passphrase_size);
    }
    return MOTECH_OK;
}

/** True when an open socket can reach a single host at an address. */
static bool target_valid(const ShimmyNetUdp *net, const MoTechNetAddress *to) {
    bool open = to->family == net->sockets[0].family || to->family == net->sockets[1].family;
    if (to->family == MOTECH_NET_FAMILY_NONE || !open || to->port == 0) {
        return false;
    }
    if (to->family == MOTECH_NET_FAMILY_IPV4) {
        return true;
    }
    bool link_local =
        to->bytes[0] == LINK_LOCAL_FIRST && (to->bytes[1] & LINK_LOCAL_MASK) == LINK_LOCAL_SECOND;
    /* Answers carry a scope only for link local addresses, so any other form never matches. */
    return to->bytes[0] != MULTICAST_FIRST && link_local == (to->scope != 0);
}

/** Counts the peers that have not ended, with those that still join. */
static uint32_t count_live(const ShimmyNetUdp *net) {
    uint32_t live = 0;
    for (const NetudpPeer *peer = net->peers; peer != nullptr; peer = peer->next) {
        live += peer->state != NETUDP_CLOSING ? 1u : 0u;
    }
    return live;
}

/** Starts a join of the host at an address. */
static int udp_connect(void *self, const MoTechNetAddress *address, MoTechNetPeerId *out) {
    ShimmyNetUdp *net = self;
    if (!net->open || net->host || address == nullptr || out == nullptr ||
        !target_valid(net, address)) {
        return MOTECH_ERR_INVALID;
    }
    if (count_live(net) >= net->max_peers || net->event_count >= JOIN_EVENTS_MAX) {
        return MOTECH_ERR_FULL;
    }
    NetudpPeer *peer = netudp_peer_add(net, netudp_new_id(net), address);
    if (peer == nullptr) {
        return MOTECH_ERR_NOMEM;
    }
    int rc = netudp_client_start(net, peer, netudp_clock_ns(nullptr));
    if (rc != MOTECH_OK) {
        netudp_peer_remove(net, peer);
        return rc;
    }
    *out = peer->id;
    return MOTECH_OK;
}

/** Finds a peer that has not ended, or returns nullptr. */
static NetudpPeer *live_peer(const ShimmyNetUdp *net, MoTechNetPeerId id) {
    NetudpPeer *peer = netudp_peer_find(net, id);
    return peer != nullptr && peer->state != NETUDP_CLOSING ? peer : nullptr;
}

/** Ends a peer after its queued messages, with a code for the other side. */
static int udp_disconnect(void *self, MoTechNetPeerId id, uint32_t code) {
    ShimmyNetUdp *net = self;
    NetudpPeer *peer = live_peer(net, id);
    if (peer == nullptr) {
        return MOTECH_ERR_NOT_FOUND;
    }
    if (peer->state != NETUDP_UP) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_LOCAL, code);
        return MOTECH_OK;
    }
    uint8_t body[END_BYTES];
    netudp_put_u32(body, code);
    int rc = netudp_outbox_push(peer, (NetudpSpan){body, sizeof(body)}, NETUDP_FLAG_END);
    if (rc != MOTECH_OK) {
        return rc;
    }
    uint64_t now = netudp_clock_ns(nullptr);
    MoTechNetEvent event = {
        .kind = MOTECH_NET_EVENT_DISCONNECT,
        .peer = peer->id,
        .reason = MOTECH_NET_REASON_LOCAL,
        .code = code,
        .receive_ns = now,
        .address = peer->address,
    };
    netudp_push_event(net, &event);
    peer->state = NETUDP_CLOSING;
    peer->deadline_ns = now + NETUDP_TIMEOUT_NS;
    net->ready = net->ready == peer ? nullptr : net->ready;
    netudp_outbox_flush(net, peer, now);
    return MOTECH_OK;
}

/** Sends one payload on a channel. */
static int udp_send(void *self, MoTechNetPeerId id, uint32_t channel, const void *data,
                    size_t size) {
    ShimmyNetUdp *net = self;
    NetudpPeer *peer = live_peer(net, id);
    if (peer == nullptr || peer->state != NETUDP_UP) {
        return MOTECH_ERR_NOT_FOUND;
    }
    bool reliable = channel == MOTECH_NET_RELIABLE;
    size_t limit = reliable ? MOTECH_NET_MAX_MESSAGE_BYTES : MOTECH_NET_MAX_PAYLOAD_BYTES;
    if (channel > MOTECH_NET_RELIABLE || size > limit || (size > 0 && data == nullptr)) {
        return MOTECH_ERR_INVALID;
    }
    uint64_t now = netudp_clock_ns(nullptr);
    if (reliable) {
        int rc = netudp_outbox_push(peer, (NetudpSpan){data, size}, 0);
        if (rc == MOTECH_OK) {
            netudp_outbox_flush(net, peer, now);
        }
        return rc;
    }
    NetudpFrame frame = {
        .kind = (uint8_t)channel,
        .value = (uint32_t)(now / NS_PER_US),
        .body = {data, size},
    };
    return netudp_send_frame(net, peer, &frame);
}

/** Sends a datagram to every host on the local links of each open socket. */
static int send_lan(ShimmyNetUdp *net, uint16_t port, NetudpSpan data) {
    int result = MOTECH_ERR_NOT_FOUND;
    for (uint32_t i = 0; i < SOCKET_COUNT; i++) {
        if (net->sockets[i].family == MOTECH_NET_FAMILY_NONE) {
            continue;
        }
        int rc = netudp_socket_send_lan(&net->sockets[i], port, data);
        if (rc == MOTECH_OK) {
            net->counters.packets_sent++;
            net->counters.bytes_sent += data.size;
        }
        result = result == MOTECH_OK ? MOTECH_OK : rc;
    }
    return result;
}

/** Sends a plain datagram to one address or to the LAN. */
static int udp_send_unconnected(void *self, const MoTechNetAddress *to, const void *data,
                                size_t size) {
    ShimmyNetUdp *net = self;
    if (!net->open || to == nullptr || size > MOTECH_NET_MAX_PAYLOAD_BYTES ||
        (size > 0 && data == nullptr)) {
        return MOTECH_ERR_INVALID;
    }
    bool lan = to->family == MOTECH_NET_FAMILY_LAN;
    if (lan ? to->port == 0 : !target_valid(net, to)) {
        return MOTECH_ERR_INVALID;
    }
    uint8_t packet[NETUDP_PREFIX_BYTES + MOTECH_NET_MAX_PAYLOAD_BYTES];
    netudp_put_prefix(packet, NETUDP_PLAIN);
    if (size > 0) {
        memcpy(packet + NETUDP_PREFIX_BYTES, data, size);
    }
    NetudpSpan whole = {packet, NETUDP_PREFIX_BYTES + size};
    return lan ? send_lan(net, to->port, whole) : netudp_transmit(net, to, whole);
}

/** Takes the oldest queued event. */
static int pop_event(ShimmyNetUdp *net, MoTechNetEvent *out) {
    if (net->event_count == 0) {
        return 0;
    }
    *out = net->events[net->event_first];
    net->event_first = (net->event_first + 1) % NETUDP_EVENTS_MAX;
    net->event_count--;
    return 1;
}

/** Takes one datagram from the sockets in turn. */
static bool receive_datagram(ShimmyNetUdp *net, NetudpDatagram *out) {
    for (uint32_t i = 0; i < SOCKET_COUNT; i++) {
        const NetudpSocket *from = &net->sockets[net->next_socket];
        net->next_socket = (net->next_socket + 1) % SOCKET_COUNT;
        if (from->family == MOTECH_NET_FAMILY_NONE) {
            continue;
        }
        *out = (NetudpDatagram){.bytes = net->packet};
        if (netudp_socket_receive(from, net->packet, sizeof(net->packet), &out->from, &out->size) ==
            1) {
            out->now_ns = netudp_clock_ns(nullptr);
            return true;
        }
    }
    return false;
}

/** Hands one datagram to its reader. Returns 1 when it wrote a payload event. */
static int take_datagram(ShimmyNetUdp *net, NetudpDatagram *datagram, MoTechNetEvent *out) {
    net->counters.packets_received++;
    net->counters.bytes_received += datagram->size;
    if (datagram->size < NETUDP_PREFIX_BYTES || datagram->size > MOTECH_NET_MAX_PACKET_BYTES) {
        net->counters.packets_refused++;
        return 0;
    }
    uint8_t kind = datagram->bytes[0];
    bool current = datagram->bytes[1] == NETUDP_WIRE_VERSION;
    if (current && (datagram->bytes[RESERVED_AT] | datagram->bytes[RESERVED_AT + 1]) != 0) {
        net->counters.packets_refused++;
        return 0;
    }
    if (current && kind == NETUDP_SEALED) {
        return netudp_peer_receive(net, datagram, out);
    }
    if (current && kind == NETUDP_PLAIN) {
        *out = (MoTechNetEvent){
            .kind = MOTECH_NET_EVENT_UNCONNECTED,
            .receive_ns = datagram->now_ns,
            .address = datagram->from,
            .data = datagram->bytes + NETUDP_PREFIX_BYTES,
            .size = datagram->size - NETUDP_PREFIX_BYTES,
        };
        return 1;
    }
    if (net->host) {
        netudp_host_receive(net, datagram);
    } else {
        netudp_client_receive(net, datagram);
    }
    return 0;
}

/** Runs every timer. */
static void service(ShimmyNetUdp *net, uint64_t now_ns, bool drained) {
    net->serviced_ns = now_ns;
    netudp_peers_service(net, now_ns, drained);
    if (drained) {
        netudp_host_service(net, now_ns);
    }
}

/** Writes the next event. */
static int udp_poll(void *self, MoTechNetEvent *out) {
    ShimmyNetUdp *net = self;
    if (out == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    if (!net->open) {
        return 0;
    }
    uint64_t now = netudp_clock_ns(nullptr);
    if (now - net->serviced_ns >= SERVICE_NS) {
        service(net, now, false); /* also for a caller that never polls until nothing waits */
    }
    for (;;) {
        while (net->event_count > 0 || net->ready != nullptr) {
            if (pop_event(net, out) == 1 || netudp_inbox_pop(net, out) == 1) {
                return 1;
            }
        }
        NetudpDatagram datagram;
        if (net->drained >= NETUDP_DATAGRAMS_PER_DRAIN || !receive_datagram(net, &datagram)) {
            break;
        }
        net->drained++;
        if (take_datagram(net, &datagram, out) == 1) {
            return 1;
        }
    }
    net->drained = 0;
    service(net, netudp_clock_ns(nullptr), true);
    return pop_event(net, out);
}

/** Reports the counters of the transport. */
static int udp_stats(void *self, MoTechNetStats *out) {
    const ShimmyNetUdp *net = self;
    if (out == nullptr || !net->open) {
        return MOTECH_ERR_INVALID;
    }
    int rc = motech_table_check(&out->table, MOTECH_TABLE_BYTES_THROUGH(MoTechNetStats, reserved));
    if (rc != MOTECH_OK) {
        return rc;
    }
    MoTechTableHeader table = out->table;
    *out = net->counters;
    out->table = table;
    out->peer_count = netudp_peers_up(net);
    return MOTECH_OK;
}

/** Reports the link quality of one peer. The loss is the share of sent packets that vanished. */
static int udp_peer_stats(void *self, MoTechNetPeerId id, MoTechNetPeerStats *out) {
    const NetudpPeer *peer = live_peer(self, id);
    if (peer == nullptr) {
        return MOTECH_ERR_NOT_FOUND;
    }
    if (out == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    int rc = motech_table_check(&out->table,
                                MOTECH_TABLE_BYTES_THROUGH(MoTechNetPeerStats, last_receive_ns));
    if (rc != MOTECH_OK) {
        return rc;
    }
    const NetudpQuality *quality = &peer->quality;
    out->rtt_ms = (float)(quality->rtt_ns / (double)NETUDP_NS_PER_MS);
    out->jitter_ms = (float)(quality->jitter_us * (double)NS_PER_US / (double)NETUDP_NS_PER_MS);
    out->packet_loss = (float)quality->loss;
    out->reserved = 0;
    out->bytes_sent = peer->bytes_sent;
    out->bytes_received = peer->bytes_received;
    out->last_receive_ns = peer->last_receive_ns;
    return MOTECH_OK;
}

/** Reports the bound address of one family. */
static int udp_local_address(void *self, uint32_t family, MoTechNetAddress *out) {
    const ShimmyNetUdp *net = self;
    if (out == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    if (family != MOTECH_NET_FAMILY_IPV4 && family != MOTECH_NET_FAMILY_IPV6) {
        return MOTECH_ERR_UNSUPPORTED;
    }
    const NetudpSocket *used = &net->sockets[family == MOTECH_NET_FAMILY_IPV6 ? 1 : 0];
    if (used->family == MOTECH_NET_FAMILY_NONE) {
        return MOTECH_ERR_NOT_FOUND;
    }
    return netudp_socket_address(used, out);
}

int shimmy_netudp_create(ShimmyNetUdp **out) {
    if (out == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    *out = calloc(1, sizeof(**out));
    return *out != nullptr ? MOTECH_OK : MOTECH_ERR_NOMEM;
}

void shimmy_netudp_destroy(ShimmyNetUdp *transport) {
    if (transport != nullptr) {
        udp_close(transport);
        free(transport);
    }
}

int shimmy_netudp_api(ShimmyNetUdp *transport, MoTechNetApi *out) {
    if (transport == nullptr || out == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    *out = (MoTechNetApi){
        .table = MOTECH_TABLE_HEADER(MoTechNetApi),
        .self = transport,
        .capabilities = MOTECH_NET_CAP_ENCRYPTED | MOTECH_NET_CAP_DISCOVERY,
        .open = udp_open,
        .close = udp_close,
        .connect = udp_connect,
        .disconnect = udp_disconnect,
        .send = udp_send,
        .send_unconnected = udp_send_unconnected,
        .poll = udp_poll,
        .stats = udp_stats,
        .peer_stats = udp_peer_stats,
        .local_address = udp_local_address,
        .clock_ns = netudp_clock_ns,
    };
    return MOTECH_OK;
}
