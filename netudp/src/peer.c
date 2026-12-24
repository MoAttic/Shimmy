/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include "monocypher.h"

#include <stdlib.h>
#include <string.h>

enum { RECEIVER_AT = 4, FRAME_RESERVED_AT = 2, FRAME_VALUE_AT = 4, PONG_BYTES = 16 };

static constexpr uint64_t PING_NS = 200 * NETUDP_NS_PER_MS;
static constexpr uint64_t JOIN_RESEND_NS = 250 * NETUDP_NS_PER_MS;
static constexpr uint64_t NS_PER_US = 1000;
static constexpr double JITTER_GAIN = 0.0625;
static constexpr double LOSS_GAIN = 0.125;

int netudp_transmit(ShimmyNetUdp *net, const MoTechNetAddress *to, NetudpSpan data) {
    for (size_t i = 0; i < sizeof(net->sockets) / sizeof(net->sockets[0]); i++) {
        if (net->sockets[i].family != to->family) {
            continue;
        }
        int rc = netudp_socket_send(&net->sockets[i], to, data);
        if (rc == MOTECH_OK) {
            net->counters.packets_sent++;
            net->counters.bytes_sent += data.size;
        }
        return rc;
    }
    return MOTECH_ERR_INVALID;
}

int netudp_send_frame(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpFrame *frame) {
    uint8_t packet[MOTECH_NET_MAX_PACKET_BYTES];
    size_t size = MOTECH_NET_OVERHEAD_BYTES + frame->body.size;
    if (size > sizeof(packet)) {
        return MOTECH_ERR_INVALID;
    }
    netudp_put_prefix(packet, NETUDP_SEALED);
    netudp_put_u32(packet + RECEIVER_AT, peer->remote_id);
    netudp_put_u64(packet + NETUDP_COUNTER_AT, peer->send_counter);
    peer->send_counter++; /* also after a refused send, so no counter seals two packets */
    uint8_t *text = packet + NETUDP_HEADER_BYTES;
    text[0] = frame->kind;
    text[1] = frame->flags;
    text[FRAME_RESERVED_AT] = 0;
    text[FRAME_RESERVED_AT + 1] = 0;
    netudp_put_u32(text + FRAME_VALUE_AT, frame->value);
    if (frame->body.size > 0) {
        memcpy(text + NETUDP_FRAME_BYTES, frame->body.data, frame->body.size);
    }
    netudp_seal(peer->send_key, packet, size);
    int rc = netudp_transmit(net, &peer->address, (NetudpSpan){packet, size});
    if (rc == MOTECH_OK) {
        peer->bytes_sent += size;
    }
    return rc;
}

void netudp_push_event(ShimmyNetUdp *net, const MoTechNetEvent *event) {
    if (net->event_count < NETUDP_EVENTS_MAX) {
        net->events[(net->event_first + net->event_count) % NETUDP_EVENTS_MAX] = *event;
        net->event_count++;
    }
}

uint32_t netudp_new_id(ShimmyNetUdp *net) {
    net->last_id++;
    net->last_id += net->last_id == 0 ? 1u : 0u;
    return net->last_id;
}

NetudpPeer *netudp_peer_add(ShimmyNetUdp *net, uint32_t id, const MoTechNetAddress *address) {
    NetudpPeer *peer = calloc(1, sizeof(*peer));
    if (peer == nullptr) {
        return nullptr;
    }
    peer->id = id;
    peer->address = *address;
    peer->next = net->peers;
    net->peers = peer;
    return peer;
}

/** Wipes and frees the secrets of a join. */
static void join_free(NetudpPeer *peer) {
    if (peer->join != nullptr) {
        crypto_wipe(peer->join, sizeof(*peer->join));
        free(peer->join);
        peer->join = nullptr;
    }
}

void netudp_peer_remove(ShimmyNetUdp *net, NetudpPeer *peer) {
    NetudpPeer **link = &net->peers;
    while (*link != nullptr && *link != peer) {
        link = &(*link)->next;
    }
    if (*link == nullptr) {
        return;
    }
    *link = peer->next;
    net->ready = net->ready == peer ? nullptr : net->ready;
    join_free(peer);
    netudp_chunks_free(peer);
    crypto_wipe(peer, sizeof(*peer));
    free(peer);
}

void netudp_peer_end(ShimmyNetUdp *net, NetudpPeer *peer, MoTechNetReason reason, uint32_t code) {
    MoTechNetEvent event = {
        .kind = MOTECH_NET_EVENT_DISCONNECT,
        .peer = peer->id,
        .reason = reason,
        .code = code,
        .receive_ns = netudp_clock_ns(nullptr),
        .address = peer->address,
    };
    netudp_push_event(net, &event);
    netudp_peer_remove(net, peer);
}

NetudpPeer *netudp_peer_find(const ShimmyNetUdp *net, uint32_t id) {
    NetudpPeer *peer = net->peers;
    while (peer != nullptr && peer->id != id) {
        peer = peer->next;
    }
    return peer;
}

NetudpPeer *netudp_peer_by_nonce(const ShimmyNetUdp *net, const MoTechNetAddress *address,
                                 const uint8_t *nonce) {
    for (NetudpPeer *peer = net->peers; peer != nullptr; peer = peer->next) {
        if (motech_net_address_equal(&peer->address, address) &&
            memcmp(peer->nonce, nonce, NETUDP_NONCE_BYTES) == 0) {
            return peer;
        }
    }
    return nullptr;
}

uint32_t netudp_peers_up(const ShimmyNetUdp *net) {
    uint32_t count = 0;
    for (const NetudpPeer *peer = net->peers; peer != nullptr; peer = peer->next) {
        count += peer->state == NETUDP_UP ? 1u : 0u;
    }
    return count;
}

void netudp_peer_up(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns) {
    join_free(peer);
    peer->state = NETUDP_UP;
    peer->last_receive_ns = now_ns;
    peer->ping_ns = now_ns;
    MoTechNetEvent event = {
        .kind = MOTECH_NET_EVENT_CONNECT,
        .peer = peer->id,
        .receive_ns = now_ns,
        .address = peer->address,
    };
    netudp_push_event(net, &event);
}

/** Updates the jitter from the send time in a frame. */
static void note_transit(NetudpQuality *quality, uint32_t sent_us, uint64_t now_ns) {
    uint32_t transit = (uint32_t)(now_ns / NS_PER_US) - sent_us;
    if (quality->has_transit) {
        int32_t change = (int32_t)(transit - quality->transit_us);
        double size = change < 0 ? -(double)change : (double)change;
        quality->jitter_us += (size - quality->jitter_us) * JITTER_GAIN;
    }
    quality->has_transit = true;
    quality->transit_us = transit;
}

/** Answers a PING with what arrived so far. */
static void send_pong(ShimmyNetUdp *net, NetudpPeer *peer, uint32_t echo) {
    uint8_t body[PONG_BYTES];
    netudp_put_u64(body, peer->replay.next);
    netudp_put_u64(body + sizeof(uint64_t), peer->received_count);
    NetudpFrame frame = {.kind = NETUDP_FRAME_PONG, .value = echo, .body = {body, sizeof(body)}};
    (void)netudp_send_frame(net, peer, &frame);
}

/** Takes the round trip and the loss of sent packets from a PONG. */
static void note_pong(NetudpPeer *peer, const NetudpFrame *frame, uint64_t now_ns) {
    NetudpQuality *quality = &peer->quality;
    uint32_t trip_us = (uint32_t)(now_ns / NS_PER_US) - frame->value;
    uint64_t next = netudp_get_u64(frame->body.data);
    uint64_t count = netudp_get_u64(frame->body.data + sizeof(uint64_t));
    if ((int32_t)trip_us < 0 || next <= quality->remote_next || count < quality->remote_count) {
        return;
    }
    netudp_quality_rtt(quality, (double)trip_us * (double)NS_PER_US);
    double sent = (double)(next - quality->remote_next);
    double arrived = (double)(count - quality->remote_count);
    double loss = arrived >= sent ? 0.0 : 1.0 - arrived / sent;
    quality->loss += (loss - quality->loss) * LOSS_GAIN;
    quality->remote_next = next;
    quality->remote_count = count;
}

/** Hands out a datagram channel payload. A SEQUENCED payload older than the newest is dropped. */
static int take_payload(NetudpPeer *peer, const NetudpFrame *frame, uint64_t counter,
                        MoTechNetEvent *out) {
    note_transit(&peer->quality, frame->value, peer->last_receive_ns);
    if (frame->kind == NETUDP_FRAME_SEQUENCED) {
        if (counter < peer->sequenced_next) {
            return 0;
        }
        peer->sequenced_next = counter + 1;
    }
    *out = (MoTechNetEvent){
        .kind = MOTECH_NET_EVENT_PACKET,
        .peer = peer->id,
        .channel = frame->kind,
        .receive_ns = peer->last_receive_ns,
        .address = peer->address,
        .data = frame->body.data,
        .size = frame->body.size,
    };
    return 1;
}

/** Checks the parts of a frame that must be zero or empty for its kind. */
static bool frame_clean(const uint8_t *text, const NetudpFrame *frame) {
    bool reserved = text[FRAME_RESERVED_AT] != 0 || text[FRAME_RESERVED_AT + 1] != 0;
    bool flagged = frame->kind != NETUDP_FRAME_RELIABLE && frame->flags != 0;
    bool filled = frame->kind == NETUDP_FRAME_PING && frame->body.size != 0;
    return !reserved && !flagged && !filled;
}

/** Takes one frame of a live peer. A malformed frame ends the peer. */
static int take_frame(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpFrame *frame,
                      uint64_t now_ns) {
    bool valid = true;
    switch (frame->kind) {
    case NETUDP_FRAME_RELIABLE:
        valid = netudp_inbox_store(peer, frame);
        net->ready = peer;
        break;
    case NETUDP_FRAME_ACK:
        valid = netudp_outbox_ack(peer, frame->value, frame->body, now_ns);
        break;
    case NETUDP_FRAME_PING:
        note_transit(&peer->quality, frame->value, now_ns);
        send_pong(net, peer, frame->value);
        break;
    case NETUDP_FRAME_PONG:
        valid = frame->body.size == PONG_BYTES;
        if (valid) {
            note_pong(peer, frame, now_ns);
        }
        break;
    default:
        valid = false;
        break;
    }
    if (!valid) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
    }
    return 0;
}

/** Opens a sealed datagram and marks its counter. */
static bool open_datagram(NetudpPeer *peer, NetudpDatagram *datagram, uint64_t counter) {
    if (datagram->size < MOTECH_NET_OVERHEAD_BYTES ||
        !netudp_replay_fresh(&peer->replay, counter) ||
        !netudp_unseal(peer->receive_key, datagram->bytes, datagram->size)) {
        return false;
    }
    netudp_replay_mark(&peer->replay, counter);
    peer->received_count++;
    peer->bytes_received += datagram->size;
    peer->last_receive_ns = datagram->now_ns;
    return true;
}

int netudp_peer_receive(ShimmyNetUdp *net, NetudpDatagram *datagram, MoTechNetEvent *out) {
    if (datagram->size < NETUDP_HEADER_BYTES) {
        net->counters.packets_refused++;
        return 0;
    }
    NetudpPeer *peer = netudp_peer_find(net, netudp_get_u32(datagram->bytes + RECEIVER_AT));
    if (peer == nullptr || peer->state < NETUDP_UP ||
        !motech_net_address_equal(&peer->address, &datagram->from)) {
        return 0; /* a late packet of a peer that is gone or not yet up */
    }
    uint64_t counter = netudp_get_u64(datagram->bytes + NETUDP_COUNTER_AT);
    if (!open_datagram(peer, datagram, counter)) {
        net->counters.packets_refused++;
        return 0;
    }
    const uint8_t *text = datagram->bytes + NETUDP_HEADER_BYTES;
    NetudpFrame frame = {
        .kind = text[0],
        .flags = text[1],
        .value = netudp_get_u32(text + FRAME_VALUE_AT),
        .body = {text + NETUDP_FRAME_BYTES, datagram->size - MOTECH_NET_OVERHEAD_BYTES},
    };
    if (peer->state == NETUDP_CLOSING) {
        if (frame.kind == NETUDP_FRAME_ACK) {
            (void)netudp_outbox_ack(peer, frame.value, frame.body, datagram->now_ns);
        }
        return 0;
    }
    if (!frame_clean(text, &frame)) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
        return 0;
    }
    if (frame.kind == NETUDP_FRAME_UNRELIABLE || frame.kind == NETUDP_FRAME_SEQUENCED) {
        return take_payload(peer, &frame, counter, out);
    }
    return take_frame(net, peer, &frame, datagram->now_ns);
}

/** Sends the packet of a join again, or gives the join up. */
static void service_join(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns, bool drained) {
    if (drained && now_ns >= peer->deadline_ns) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_TIMEOUT, 0);
        return;
    }
    if (now_ns >= peer->resend_ns) {
        peer->resend_ns = now_ns + JOIN_RESEND_NS;
        (void)netudp_transmit(net, &peer->address,
                              (NetudpSpan){peer->join->packet, peer->join->size});
    }
}

/** Confirms, measures and resends for a live peer, or ends a silent one. */
static void service_up(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns, bool drained) {
    if (drained && now_ns > peer->last_receive_ns &&
        now_ns - peer->last_receive_ns >= NETUDP_TIMEOUT_NS) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_TIMEOUT, 0);
        return;
    }
    if (peer->inbox.ack_due) {
        netudp_inbox_ack(net, peer);
    }
    if (now_ns >= peer->ping_ns) {
        peer->ping_ns = now_ns + PING_NS;
        NetudpFrame ping = {.kind = NETUDP_FRAME_PING, .value = (uint32_t)(now_ns / NS_PER_US)};
        (void)netudp_send_frame(net, peer, &ping);
    }
    netudp_outbox_flush(net, peer, now_ns);
}

void netudp_peers_service(ShimmyNetUdp *net, uint64_t now_ns, bool drained) {
    NetudpPeer *peer = net->peers;
    while (peer != nullptr) {
        NetudpPeer *next = peer->next;
        if (peer->state < NETUDP_UP) {
            service_join(net, peer, now_ns, drained);
        } else if (peer->state == NETUDP_UP) {
            service_up(net, peer, now_ns, drained);
        } else if (peer->outbox.head == nullptr || now_ns >= peer->deadline_ns) {
            netudp_peer_remove(net, peer);
        } else {
            netudp_outbox_flush(net, peer, now_ns);
        }
        peer = next;
    }
}
