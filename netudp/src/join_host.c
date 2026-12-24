/* SPDX-License-Identifier: MIT */
#include "handshake.h"

#include "monocypher.h"

#include <stdlib.h>
#include <string.h>

/*
 * The host side of a join. It keeps no memory of an address until that address returned its cookie.
 * The client proves the key first, so every guess of a passphrase shows as a failed exchange.
 */

static_assert(sizeof(((NetudpPending *)nullptr)->reply) >= NETUDP_ANSWER_BYTES);

/** Starts an answer with its kind, one number and the nonce of the client. */
static void begin_reply(uint8_t *out, NetudpKind kind, uint32_t word, const uint8_t *nonce) {
    netudp_put_prefix(out, kind);
    netudp_put_u32(out + NETUDP_WORD_AT, word);
    memcpy(out + NETUDP_NONCE_AT, nonce, NETUDP_NONCE_BYTES);
}

/** Sends a refusal for a datagram. */
static void refuse(ShimmyNetUdp *net, const NetudpDatagram *datagram, MoTechNetReason reason) {
    uint8_t reply[NETUDP_REFUSE_BYTES];
    begin_reply(reply, NETUDP_REFUSE, reason, datagram->bytes + NETUDP_NONCE_AT);
    (void)netudp_transmit(net, &datagram->from, (NetudpSpan){reply, sizeof(reply)});
}

/** True when an ABI version can join this one. */
static bool abi_matches(uint32_t abi) {
    return MOTECH_ABI_VERSION_MAJOR(abi) == MOTECH_ABI_MAJOR;
}

/** True when the padding of a first packet is zero. */
static bool padding_clean(const NetudpDatagram *datagram) {
    uint8_t any = 0;
    for (size_t i = NETUDP_BODY_AT; i < datagram->size; i++) {
        any |= datagram->bytes[i];
    }
    return any == 0;
}

/** Answers the padded first packet with a cookie and forgets it. */
static void take_hello(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    if (datagram->size != NETUDP_HELLO_BYTES) {
        net->counters.packets_refused++;
        return;
    }
    uint32_t abi = netudp_get_u32(datagram->bytes + NETUDP_WORD_AT);
    if (datagram->bytes[1] != NETUDP_WIRE_VERSION || !abi_matches(abi)) {
        refuse(net, datagram, MOTECH_NET_REASON_VERSION);
        return;
    }
    if (!padding_clean(datagram)) {
        net->counters.packets_refused++;
        return;
    }
    uint8_t reply[NETUDP_CHALLENGE_BYTES];
    begin_reply(reply, NETUDP_CHALLENGE, MOTECH_ABI_VERSION, datagram->bytes + NETUDP_NONCE_AT);
    motech_net_cookie_make(net->cookie_secret, &datagram->from, datagram->now_ns,
                           reply + NETUDP_BODY_AT);
    (void)netudp_transmit(net, &datagram->from, (NetudpSpan){reply, sizeof(reply)});
}

/** Finds a pending exchange, or returns nullptr. */
static NetudpPending *pending_find(const ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    for (NetudpPending *p = net->pendings; p != nullptr; p = p->next) {
        if (motech_net_address_equal(&p->address, &datagram->from) &&
            memcmp(p->nonce, datagram->bytes + NETUDP_NONCE_AT, NETUDP_NONCE_BYTES) == 0) {
            return p;
        }
    }
    return nullptr;
}

/** True when there is room for one more pending exchange of an address. */
static bool pending_room(const ShimmyNetUdp *net, const MoTechNetAddress *address) {
    MoTechNetAddress source = netudp_limit_source(address);
    uint32_t total = 0;
    uint32_t same = 0;
    for (const NetudpPending *p = net->pendings; p != nullptr; p = p->next) {
        MoTechNetAddress other = netudp_limit_source(&p->address);
        total++;
        same += motech_net_address_equal(&other, &source) ? 1u : 0u;
    }
    return total < NETUDP_PENDING_MAX && same < NETUDP_PENDING_PER_ADDRESS;
}

/** Unlinks a pending exchange, wipes its keys and frees it. */
static void pending_remove(ShimmyNetUdp *net, NetudpPending *pending) {
    NetudpPending **link = &net->pendings;
    while (*link != nullptr && *link != pending) {
        link = &(*link)->next;
    }
    if (*link != nullptr) {
        *link = pending->next;
        crypto_wipe(pending, sizeof(*pending));
        free(pending);
    }
}

/** Sends the stored answer of a pending exchange. */
static void pending_reply(ShimmyNetUdp *net, const NetudpPending *pending) {
    (void)netudp_transmit(net, &pending->address,
                          (NetudpSpan){pending->reply, pending->reply_size});
}

/** Wipes a pending exchange and keeps only its refusal, in case the first copy is lost. */
static void pending_refuse(ShimmyNetUdp *net, NetudpPending *pending, MoTechNetReason reason) {
    crypto_wipe(&pending->keys, sizeof(pending->keys));
    pending->refused = true;
    pending->reply_size = NETUDP_REFUSE_BYTES;
    begin_reply(pending->reply, NETUDP_REFUSE, reason, pending->nonce);
    pending_reply(net, pending);
}

/** Runs the host side of the exchange for the share in a datagram. */
static void pending_start(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    NetudpPending *pending = calloc(1, sizeof(*pending));
    if (pending == nullptr) {
        return;
    }
    const uint8_t *bytes = datagram->bytes;
    pending->address = datagram->from;
    memcpy(pending->nonce, bytes + NETUDP_NONCE_AT, NETUDP_NONCE_BYTES);
    pending->id = netudp_new_id(net);
    pending->client_id = netudp_get_u32(bytes + NETUDP_SHARE_ID_AT);
    pending->deadline_ns = datagram->now_ns + NETUDP_TIMEOUT_NS;
    pending->next = net->pendings;
    net->pendings = pending;
    NetudpDeal deal = {
        .client_abi = netudp_get_u32(bytes + NETUDP_WORD_AT),
        .host_abi = MOTECH_ABI_VERSION,
        .client_id = pending->client_id,
        .host_id = pending->id,
    };
    memcpy(deal.sid, pending->nonce, NETUDP_NONCE_BYTES);
    memcpy(deal.sid + NETUDP_NONCE_BYTES, bytes + NETUDP_BODY_AT, MOTECH_NET_COOKIE_BYTES);
    memcpy(deal.client_share, bytes + NETUDP_SHARE_KEY_AT, NETUDP_KEY_BYTES);
    uint8_t scalar[NETUDP_KEY_BYTES];
    if (netudp_exchange_share(net, deal.sid, scalar, deal.host_share) != MOTECH_OK) {
        pending_remove(net, pending);
        return;
    }
    bool valid = netudp_exchange_keys(&deal, scalar, deal.client_share, &pending->keys);
    crypto_wipe(scalar, sizeof(scalar));
    if (!valid) {
        netudp_limit_fail(&net->limiter, &pending->address, datagram->now_ns);
        pending_refuse(net, pending, MOTECH_NET_REASON_PASSPHRASE);
        return;
    }
    begin_reply(pending->reply, NETUDP_ANSWER, MOTECH_ABI_VERSION, pending->nonce);
    netudp_put_u32(pending->reply + NETUDP_BODY_AT, pending->id);
    memcpy(pending->reply + NETUDP_ANSWER_KEY_AT, deal.host_share, NETUDP_KEY_BYTES);
    pending->reply_size = NETUDP_ANSWER_BYTES;
    pending_reply(net, pending);
}

/** Takes a share that carries a cookie. */
static void take_share(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    if (datagram->size != NETUDP_SHARE_BYTES ||
        !motech_net_cookie_verify(net->cookie_secret, &datagram->from, datagram->now_ns,
                                  datagram->bytes + NETUDP_BODY_AT)) {
        net->counters.packets_refused++;
        return;
    }
    const NetudpPending *known = pending_find(net, datagram);
    if (known != nullptr) {
        pending_reply(net, known);
        return;
    }
    const uint8_t *nonce = datagram->bytes + NETUDP_NONCE_AT;
    if (netudp_peer_by_nonce(net, &datagram->from, nonce) != nullptr) {
        return; /* a late copy, the peer is already up */
    }
    if (!abi_matches(netudp_get_u32(datagram->bytes + NETUDP_WORD_AT))) {
        refuse(net, datagram, MOTECH_NET_REASON_VERSION);
    } else if (netudp_limit_reached(&net->limiter, &datagram->from, datagram->now_ns)) {
        refuse(net, datagram, MOTECH_NET_REASON_LIMITED);
    } else if (netudp_peers_up(net) >= net->max_peers) {
        refuse(net, datagram, MOTECH_NET_REASON_FULL);
    } else if (pending_room(net, &datagram->from)) {
        pending_start(net, datagram);
    }
}

/** Sends the proof of the host. */
static void send_accept(ShimmyNetUdp *net, const NetudpPeer *peer) {
    uint8_t reply[NETUDP_PROOF_BYTES];
    begin_reply(reply, NETUDP_ACCEPT, peer->remote_id, peer->nonce);
    memcpy(reply + NETUDP_BODY_AT, peer->host_tag, NETUDP_TAG_BYTES);
    (void)netudp_transmit(net, &peer->address, (NetudpSpan){reply, sizeof(reply)});
}

/** Frees the oldest peer that only sends its last chunks when too many of them wait. */
static void bound_closing(ShimmyNetUdp *net) {
    uint32_t count = 0;
    NetudpPeer *oldest = nullptr;
    for (NetudpPeer *peer = net->peers; peer != nullptr; peer = peer->next) {
        if (peer->state == NETUDP_CLOSING) {
            count++;
            oldest = oldest == nullptr || peer->deadline_ns < oldest->deadline_ns ? peer : oldest;
        }
    }
    if (count >= net->max_peers) {
        netudp_peer_remove(net, oldest);
    }
}

/** Turns a proved exchange into a peer. */
static void pending_accept(ShimmyNetUdp *net, NetudpPending *pending, uint64_t now_ns) {
    bound_closing(net);
    NetudpPeer *peer = netudp_peer_add(net, pending->id, &pending->address);
    if (peer == nullptr) {
        return; /* the client repeats its proof */
    }
    peer->remote_id = pending->client_id;
    memcpy(peer->nonce, pending->nonce, sizeof(peer->nonce));
    memcpy(peer->host_tag, pending->keys.host_tag, sizeof(peer->host_tag));
    memcpy(peer->send_key, pending->keys.host_key, sizeof(peer->send_key));
    memcpy(peer->receive_key, pending->keys.client_key, sizeof(peer->receive_key));
    pending_remove(net, pending);
    send_accept(net, peer);
    netudp_peer_up(net, peer, now_ns);
}

/** Checks the proof of a client. The limit is tested first, so parallel guesses gain nothing. */
static void take_proof(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    if (datagram->size != NETUDP_PROOF_BYTES) {
        net->counters.packets_refused++;
        return;
    }
    const uint8_t *nonce = datagram->bytes + NETUDP_NONCE_AT;
    const NetudpPeer *peer = netudp_peer_by_nonce(net, &datagram->from, nonce);
    if (peer != nullptr) {
        if (peer->state == NETUDP_UP) {
            send_accept(net, peer);
        }
        return;
    }
    NetudpPending *pending = pending_find(net, datagram);
    if (pending == nullptr) {
        net->counters.packets_refused++;
        return;
    }
    if (pending->refused) {
        pending_reply(net, pending);
    } else if (netudp_limit_reached(&net->limiter, &datagram->from, datagram->now_ns)) {
        pending_refuse(net, pending, MOTECH_NET_REASON_LIMITED);
    } else if (crypto_verify64(pending->keys.client_tag, datagram->bytes + NETUDP_BODY_AT) != 0) {
        netudp_limit_fail(&net->limiter, &datagram->from, datagram->now_ns);
        pending_refuse(net, pending, MOTECH_NET_REASON_PASSPHRASE);
    } else if (netudp_peers_up(net) >= net->max_peers) {
        pending_refuse(net, pending, MOTECH_NET_REASON_FULL);
    } else {
        pending_accept(net, pending, datagram->now_ns);
    }
}

void netudp_host_receive(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    uint8_t kind = datagram->bytes[0];
    if (kind == NETUDP_HELLO) {
        take_hello(net, datagram);
        return;
    }
    if (datagram->bytes[1] != NETUDP_WIRE_VERSION) {
        net->counters.packets_refused++;
    } else if (kind == NETUDP_SHARE) {
        take_share(net, datagram);
    } else if (kind == NETUDP_PROOF) {
        take_proof(net, datagram);
    } else {
        net->counters.packets_refused++;
    }
}

void netudp_host_service(ShimmyNetUdp *net, uint64_t now_ns) {
    NetudpPending *pending = net->pendings;
    while (pending != nullptr) {
        NetudpPending *next = pending->next;
        if (now_ns >= pending->deadline_ns) {
            if (!pending->refused) {
                netudp_limit_fail(&net->limiter, &pending->address, now_ns);
            }
            pending_remove(net, pending);
        }
        pending = next;
    }
}

void netudp_host_reset(ShimmyNetUdp *net) {
    while (net->pendings != nullptr) {
        pending_remove(net, net->pendings);
    }
}
