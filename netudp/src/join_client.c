/* SPDX-License-Identifier: MIT */
#include "handshake.h"

#include "monocypher.h"

#include <stdlib.h>
#include <string.h>

/** Starts the packet that the join repeats until its answer arrives. */
static uint8_t *begin_packet(NetudpPeer *peer, NetudpKind kind, uint32_t word, size_t size) {
    NetudpJoin *join = peer->join;
    memset(join->packet, 0, sizeof(join->packet));
    netudp_put_prefix(join->packet, kind);
    netudp_put_u32(join->packet + NETUDP_WORD_AT, word);
    memcpy(join->packet + NETUDP_NONCE_AT, peer->nonce, NETUDP_NONCE_BYTES);
    join->size = size;
    return join->packet;
}

int netudp_client_start(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns) {
    int rc = netudp_random(peer->nonce, sizeof(peer->nonce));
    if (rc != MOTECH_OK) {
        return rc;
    }
    peer->join = calloc(1, sizeof(*peer->join));
    if (peer->join == nullptr) {
        return MOTECH_ERR_NOMEM;
    }
    peer->state = NETUDP_JOIN_HELLO;
    peer->deadline_ns = now_ns + NETUDP_TIMEOUT_NS;
    (void)begin_packet(peer, NETUDP_HELLO, MOTECH_ABI_VERSION, NETUDP_HELLO_BYTES);
    netudp_peers_service(net, now_ns, false);
    return MOTECH_OK;
}

/** Sends the current packet of a join at the next service. */
static void send_now(NetudpPeer *peer, NetudpState state) {
    peer->state = state;
    peer->resend_ns = 0;
}

/** Ends a join when the host names another major ABI version. */
static bool host_abi_matches(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpDatagram *datagram) {
    uint32_t abi = netudp_get_u32(datagram->bytes + NETUDP_WORD_AT);
    if (MOTECH_ABI_VERSION_MAJOR(abi) == MOTECH_ABI_MAJOR) {
        return true;
    }
    netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
    return false;
}

/** Takes the cookie of the host and sends the share of the client. */
static void take_challenge(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpDatagram *datagram) {
    if (peer->state != NETUDP_JOIN_HELLO || !host_abi_matches(net, peer, datagram)) {
        return;
    }
    NetudpDeal *deal = &peer->join->deal;
    const uint8_t *cookie = datagram->bytes + NETUDP_BODY_AT;
    memcpy(deal->sid, peer->nonce, NETUDP_NONCE_BYTES);
    memcpy(deal->sid + NETUDP_NONCE_BYTES, cookie, MOTECH_NET_COOKIE_BYTES);
    deal->client_abi = MOTECH_ABI_VERSION;
    deal->client_id = peer->id;
    if (netudp_exchange_share(net, deal->sid, peer->join->scalar, deal->client_share) !=
        MOTECH_OK) {
        return; /* no random bytes now, so the HELLO repeats */
    }
    uint8_t *packet = begin_packet(peer, NETUDP_SHARE, MOTECH_ABI_VERSION, NETUDP_SHARE_BYTES);
    memcpy(packet + NETUDP_BODY_AT, cookie, MOTECH_NET_COOKIE_BYTES);
    netudp_put_u32(packet + NETUDP_SHARE_ID_AT, peer->id);
    memcpy(packet + NETUDP_SHARE_KEY_AT, deal->client_share, NETUDP_KEY_BYTES);
    send_now(peer, NETUDP_JOIN_SHARE);
}

/** Takes the share of the host and sends the proof of the client. */
static void take_answer(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpDatagram *datagram) {
    if (peer->state != NETUDP_JOIN_SHARE || !host_abi_matches(net, peer, datagram)) {
        return;
    }
    NetudpJoin *join = peer->join;
    join->deal.host_abi = netudp_get_u32(datagram->bytes + NETUDP_WORD_AT);
    join->deal.host_id = netudp_get_u32(datagram->bytes + NETUDP_BODY_AT);
    memcpy(join->deal.host_share, datagram->bytes + NETUDP_ANSWER_KEY_AT, NETUDP_KEY_BYTES);
    bool valid =
        netudp_exchange_keys(&join->deal, join->scalar, join->deal.host_share, &join->keys);
    crypto_wipe(join->scalar, sizeof(join->scalar));
    if (!valid) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_PASSPHRASE, 0);
        return;
    }
    peer->remote_id = join->deal.host_id;
    uint8_t *packet = begin_packet(peer, NETUDP_PROOF, peer->remote_id, NETUDP_PROOF_BYTES);
    memcpy(packet + NETUDP_BODY_AT, join->keys.client_tag, NETUDP_TAG_BYTES);
    send_now(peer, NETUDP_JOIN_PROOF);
}

/** Checks the proof of the host and brings the peer up. */
static void take_accept(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpDatagram *datagram) {
    if (peer->state != NETUDP_JOIN_PROOF) {
        return;
    }
    const NetudpKeys *keys = &peer->join->keys;
    if (crypto_verify64(keys->host_tag, datagram->bytes + NETUDP_BODY_AT) != 0) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_PASSPHRASE, 0);
        return;
    }
    memcpy(peer->send_key, keys->client_key, NETUDP_KEY_BYTES);
    memcpy(peer->receive_key, keys->host_key, NETUDP_KEY_BYTES);
    netudp_peer_up(net, peer, datagram->now_ns);
}

/** Ends a join for the reason that the host gave. */
static void take_refuse(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpDatagram *datagram) {
    uint32_t reason = netudp_get_u32(datagram->bytes + NETUDP_WORD_AT);
    if (reason >= MOTECH_NET_REASON_PASSPHRASE && reason <= MOTECH_NET_REASON_VERSION) {
        netudp_peer_end(net, peer, (MoTechNetReason)reason, 0);
    } else {
        net->counters.packets_refused++;
    }
}

/** The only size of an answer of the host, or 0 for a kind that no host sends. */
static size_t answer_size(uint8_t kind) {
    switch (kind) {
    case NETUDP_CHALLENGE:
        return NETUDP_CHALLENGE_BYTES;
    case NETUDP_ANSWER:
        return NETUDP_ANSWER_BYTES;
    case NETUDP_ACCEPT:
        return NETUDP_PROOF_BYTES;
    case NETUDP_REFUSE:
        return NETUDP_REFUSE_BYTES;
    default:
        return 0;
    }
}

void netudp_client_receive(ShimmyNetUdp *net, const NetudpDatagram *datagram) {
    uint8_t kind = datagram->bytes[0];
    /* A host of another wire version can only refuse. */
    bool version_ok = datagram->bytes[1] == NETUDP_WIRE_VERSION || kind == NETUDP_REFUSE;
    if (!version_ok || datagram->size != answer_size(kind)) {
        net->counters.packets_refused++;
        return;
    }
    NetudpPeer *peer =
        netudp_peer_by_nonce(net, &datagram->from, datagram->bytes + NETUDP_NONCE_AT);
    if (peer == nullptr || peer->state >= NETUDP_UP) {
        return; /* a late answer to a join that has ended */
    }
    switch (kind) {
    case NETUDP_CHALLENGE:
        take_challenge(net, peer, datagram);
        break;
    case NETUDP_ANSWER:
        take_answer(net, peer, datagram);
        break;
    case NETUDP_ACCEPT:
        take_accept(net, peer, datagram);
        break;
    default: /* REFUSE, the last kind with a size */
        take_refuse(net, peer, datagram);
        break;
    }
}
