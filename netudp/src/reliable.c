/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include <stdlib.h>
#include <string.h>

/*
 * The reliable channel. A message is split into chunks with rising sequence numbers. The receiver
 * confirms them with the first missing number and a bit map. A chunk counts as lost when one sent
 * clearly later has arrived, or when its timer ends.
 */

enum { BYTE_BITS = 8, END_BYTES = 4, BACKOFF_MAX = 5 };

static constexpr double WINDOW_FIRST = 32.0;
static constexpr double WINDOW_MIN = 8.0;
static constexpr double WINDOW_LAST = (double)NETUDP_WINDOW_MAX;
static constexpr double WINDOW_CUT = 0.5;
static constexpr double RTT_GAIN = 0.125;
static constexpr double SPREAD_GAIN = 0.25;
static constexpr double SPREAD_REACH = 4.0;
static constexpr double REORDER_SHARE = 0.25;
static constexpr double REORDER_MIN_NS = 2e6;
static constexpr double RESEND_MIN_NS = 50e6;
static constexpr double RESEND_FIRST_NS = 250e6;
static constexpr double RESEND_MAX_NS = 1000e6;

/** The signed distance from one sequence number to another across the wrap. */
static int32_t distance(uint32_t from, uint32_t to) {
    return (int32_t)(to - from);
}

void netudp_quality_rtt(NetudpQuality *quality, double sample_ns) {
    if (!quality->has_rtt) {
        quality->has_rtt = true;
        quality->rtt_ns = sample_ns;
        quality->rtt_spread_ns = sample_ns / 2;
        return;
    }
    double error = sample_ns - quality->rtt_ns;
    double spread = error < 0 ? -error : error;
    quality->rtt_ns += error * RTT_GAIN;
    quality->rtt_spread_ns += (spread - quality->rtt_spread_ns) * SPREAD_GAIN;
}

/** The time after which a chunk without an answer is sent again. */
static double resend_after(const NetudpQuality *quality, uint32_t sends) {
    double wait = RESEND_FIRST_NS;
    if (quality->has_rtt) {
        wait = quality->rtt_ns + SPREAD_REACH * quality->rtt_spread_ns;
        wait = wait < RESEND_MIN_NS ? RESEND_MIN_NS : wait;
    }
    for (uint32_t i = 1; i < sends && i < BACKOFF_MAX; i++) {
        wait *= 2;
    }
    return wait > RESEND_MAX_NS ? RESEND_MAX_NS : wait;
}

/** Makes a chunk with a copy of its bytes, or returns nullptr. */
static NetudpChunk *chunk_new(NetudpSpan bytes, uint8_t flags, uint32_t sequence) {
    NetudpChunk *chunk = calloc(1, sizeof(*chunk) + bytes.size);
    if (chunk == nullptr) {
        return nullptr;
    }
    chunk->sequence = sequence;
    chunk->flags = flags;
    chunk->size = bytes.size;
    if (bytes.size > 0) {
        memcpy(chunk->data, bytes.data, bytes.size);
    }
    return chunk;
}

/** Frees a list of chunks. */
static void list_free(NetudpChunk *chunk) {
    while (chunk != nullptr) {
        NetudpChunk *next = chunk->next;
        free(chunk);
        chunk = next;
    }
}

int netudp_outbox_push(NetudpPeer *peer, NetudpSpan message, uint8_t flags) {
    NetudpOutbox *box = &peer->outbox;
    size_t limit = MOTECH_NET_MAX_PAYLOAD_BYTES;
    uint32_t count = message.size == 0 ? 1 : (uint32_t)((message.size - 1) / limit + 1);
    bool ends = (flags & NETUDP_FLAG_END) != 0;
    if (!ends && box->count + count > NETUDP_OUTBOX_CHUNKS) {
        return MOTECH_ERR_FULL;
    }
    NetudpChunk *first = nullptr;
    NetudpChunk *last = nullptr;
    for (uint32_t i = 0; i < count; i++) {
        size_t at = i * limit;
        size_t left = message.size - at;
        NetudpSpan part = {message.size == 0 ? nullptr : message.data + at,
                           left < limit ? left : limit};
        uint8_t mark = i + 1 == count ? (uint8_t)(flags | NETUDP_FLAG_LAST) : flags;
        NetudpChunk *chunk = chunk_new(part, mark, box->next_sequence + i);
        if (chunk == nullptr) {
            list_free(first);
            return MOTECH_ERR_NOMEM;
        }
        *(last == nullptr ? &first : &last->next) = chunk;
        last = chunk;
    }
    *(box->tail == nullptr ? &box->head : &box->tail->next) = first;
    box->tail = last;
    box->count += count;
    box->next_sequence += count;
    return MOTECH_OK;
}

/** Lowers the window once per round trip after a loss. */
static void cut_window(NetudpPeer *peer, uint64_t now_ns) {
    NetudpOutbox *box = &peer->outbox;
    if (box->cut_ns != 0 && (double)(now_ns - box->cut_ns) < peer->quality.rtt_ns) {
        return;
    }
    box->cut_ns = now_ns;
    box->threshold = box->window * WINDOW_CUT;
    box->threshold = box->threshold < WINDOW_MIN ? WINDOW_MIN : box->threshold;
    box->window = box->threshold;
}

/** Raises the window for one chunk that arrived. */
static void grow_window(NetudpOutbox *box) {
    box->window += box->window < box->threshold ? 1.0 : 1.0 / box->window;
    box->window = box->window > WINDOW_LAST ? WINDOW_LAST : box->window;
}

/** Marks a chunk in flight as lost when a later one overtook it or its timer ended. */
static void judge_chunk(NetudpPeer *peer, NetudpChunk *chunk, uint64_t now_ns) {
    if (chunk->sends == 0 || chunk->acked || chunk->lost) {
        return;
    }
    double reorder = peer->quality.rtt_ns * REORDER_SHARE;
    reorder = reorder < REORDER_MIN_NS ? REORDER_MIN_NS : reorder;
    bool overtaken = (double)chunk->sent_ns + reorder < (double)peer->outbox.newest_acked_ns;
    bool late = now_ns > chunk->sent_ns &&
                (double)(now_ns - chunk->sent_ns) > resend_after(&peer->quality, chunk->sends);
    if (overtaken || late) {
        chunk->lost = true;
        cut_window(peer, now_ns);
    }
}

/** Sends one chunk. */
static bool send_chunk(ShimmyNetUdp *net, NetudpPeer *peer, NetudpChunk *chunk) {
    NetudpFrame frame = {
        .kind = NETUDP_FRAME_RELIABLE,
        .flags = chunk->flags,
        .value = chunk->sequence,
        .body = {chunk->data, chunk->size},
    };
    if (netudp_send_frame(net, peer, &frame) != MOTECH_OK) {
        return false;
    }
    chunk->sent_ns = netudp_clock_ns(nullptr);
    chunk->sends++;
    chunk->lost = false;
    return true;
}

/** The end of the chunks that the receiver has room for. */
static bool in_reach(const NetudpOutbox *box, const NetudpChunk *chunk) {
    return chunk != nullptr &&
           distance(box->head->sequence, chunk->sequence) < (int32_t)NETUDP_WINDOW_MAX;
}

void netudp_outbox_flush(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns) {
    NetudpOutbox *box = &peer->outbox;
    if (box->window <= 0) {
        box->window = WINDOW_FIRST;
        box->threshold = WINDOW_LAST;
    }
    double flying = 0;
    for (NetudpChunk *c = box->head; in_reach(box, c); c = c->next) {
        judge_chunk(peer, c, now_ns);
        flying += c->sends > 0 && !c->acked && !c->lost ? 1.0 : 0.0;
    }
    for (NetudpChunk *c = box->head; in_reach(box, c) && flying < box->window; c = c->next) {
        if (c->acked || (c->sends > 0 && !c->lost)) {
            continue;
        }
        if (!send_chunk(net, peer, c)) {
            return;
        }
        flying += 1.0;
    }
}

/** Takes the proof that one chunk arrived. */
static void chunk_arrived(NetudpPeer *peer, NetudpChunk *chunk, uint64_t now_ns) {
    if (chunk->acked) {
        return;
    }
    chunk->acked = true;
    grow_window(&peer->outbox);
    if (chunk->sent_ns > peer->outbox.newest_acked_ns) {
        peer->outbox.newest_acked_ns = chunk->sent_ns;
    }
    if (chunk->sends == 1 && now_ns >= chunk->sent_ns) {
        netudp_quality_rtt(&peer->quality, (double)(now_ns - chunk->sent_ns));
    }
}

/** True when a bit map names the chunk `at` places after the first missing one. */
static bool map_has(NetudpSpan map, int32_t at) {
    if (at < 0 || at >= NETUDP_INBOX_CHUNKS) {
        return false;
    }
    return ((map.data[at / BYTE_BITS] >> (at % BYTE_BITS)) & 1) != 0;
}

bool netudp_outbox_ack(NetudpPeer *peer, uint32_t next, NetudpSpan map, uint64_t now_ns) {
    NetudpOutbox *box = &peer->outbox;
    if (map.size != NETUDP_ACK_BYTES || distance(next, box->next_sequence) < 0) {
        return false;
    }
    for (NetudpChunk *c = box->head; in_reach(box, c); c = c->next) {
        int32_t at = distance(next, c->sequence);
        if (c->sends > 0 && (at < 0 || map_has(map, at))) {
            chunk_arrived(peer, c, now_ns);
        }
    }
    while (box->head != nullptr && box->head->acked && distance(next, box->head->sequence) < 0) {
        NetudpChunk *done = box->head;
        box->head = done->next;
        box->tail = box->head == nullptr ? nullptr : box->tail;
        box->count--;
        free(done);
    }
    return true;
}

bool netudp_inbox_store(NetudpPeer *peer, const NetudpFrame *frame) {
    NetudpInbox *box = &peer->inbox;
    if ((frame->flags & ~(NETUDP_FLAG_LAST | NETUDP_FLAG_END)) != 0) {
        return false;
    }
    bool ends = (frame->flags & NETUDP_FLAG_END) != 0;
    if (ends && (frame->body.size != END_BYTES || (frame->flags & NETUDP_FLAG_LAST) == 0)) {
        return false;
    }
    box->ack_due = true;
    int32_t ahead = distance(box->base, frame->value);
    if (ahead < 0 || ahead >= NETUDP_INBOX_CHUNKS) {
        return true; /* seen before, or sent before there is room */
    }
    NetudpChunk **slot = &box->slots[frame->value % NETUDP_INBOX_CHUNKS];
    if (*slot != nullptr) {
        return true;
    }
    *slot = chunk_new(frame->body, frame->flags, frame->value);
    if (*slot == nullptr) {
        return false;
    }
    while (distance(box->base, box->edge) < NETUDP_INBOX_CHUNKS &&
           box->slots[box->edge % NETUDP_INBOX_CHUNKS] != nullptr) {
        box->edge++;
    }
    return true;
}

void netudp_inbox_ack(ShimmyNetUdp *net, NetudpPeer *peer) {
    NetudpInbox *box = &peer->inbox;
    uint8_t map[NETUDP_ACK_BYTES] = {0};
    int32_t room = NETUDP_INBOX_CHUNKS - distance(box->base, box->edge);
    for (int32_t i = 0; i < room; i++) {
        bool held = box->slots[(box->edge + (uint32_t)i) % NETUDP_INBOX_CHUNKS] != nullptr;
        map[i / BYTE_BITS] |= (uint8_t)((held ? 1u : 0u) << (i % BYTE_BITS));
    }
    NetudpFrame frame = {
        .kind = NETUDP_FRAME_ACK,
        .value = box->edge,
        .body = {map, sizeof(map)},
    };
    if (netudp_send_frame(net, peer, &frame) == MOTECH_OK) {
        box->ack_due = false;
    }
}

/** Counts the chunks of the first message. Returns 0 while it is not whole. */
static uint32_t whole_chunks(const NetudpInbox *box) {
    for (uint32_t at = box->base; at != box->edge; at++) {
        if ((box->slots[at % NETUDP_INBOX_CHUNKS]->flags & NETUDP_FLAG_LAST) != 0) {
            return at - box->base + 1;
        }
    }
    return 0;
}

/** True when a chunk after the first carries the END flag, which only a message of one chunk may. */
static bool stray_end(const NetudpInbox *box, uint32_t count) {
    for (uint32_t i = 1; i < count; i++) {
        if ((box->slots[(box->base + i) % NETUDP_INBOX_CHUNKS]->flags & NETUDP_FLAG_END) != 0) {
            return true;
        }
    }
    return false;
}

/** Joins the chunks of the first message and frees them. */
static size_t take_message(NetudpInbox *box, uint32_t count, uint8_t *out) {
    size_t size = 0;
    for (uint32_t i = 0; i < count; i++) {
        NetudpChunk **slot = &box->slots[box->base % NETUDP_INBOX_CHUNKS];
        memcpy(out + size, (*slot)->data, (*slot)->size);
        size += (*slot)->size;
        free(*slot);
        *slot = nullptr;
        box->base++;
    }
    return size;
}

int netudp_inbox_pop(ShimmyNetUdp *net, MoTechNetEvent *out) {
    NetudpPeer *peer = net->ready;
    if (peer == nullptr) {
        return 0;
    }
    NetudpInbox *box = &peer->inbox;
    uint32_t count = whole_chunks(box);
    if (count == 0) {
        net->ready = nullptr;
        if (box->edge - box->base >= NETUDP_MESSAGE_CHUNKS) {
            netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
        }
        return 0;
    }
    if (count > NETUDP_MESSAGE_CHUNKS || stray_end(box, count)) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
        return 0;
    }
    bool ends = (box->slots[box->base % NETUDP_INBOX_CHUNKS]->flags & NETUDP_FLAG_END) != 0;
    size_t size = take_message(box, count, net->message);
    if (ends) {
        netudp_inbox_ack(net, peer);
        netudp_peer_end(net, peer, MOTECH_NET_REASON_REMOTE, netudp_get_u32(net->message));
        return 0;
    }
    if (size > MOTECH_NET_MAX_MESSAGE_BYTES) {
        netudp_peer_end(net, peer, MOTECH_NET_REASON_VERSION, 0);
        return 0;
    }
    *out = (MoTechNetEvent){
        .kind = MOTECH_NET_EVENT_PACKET,
        .peer = peer->id,
        .channel = MOTECH_NET_RELIABLE,
        .receive_ns = peer->last_receive_ns,
        .address = peer->address,
        .data = net->message,
        .size = size,
    };
    return 1;
}

void netudp_chunks_free(NetudpPeer *peer) {
    list_free(peer->outbox.head);
    peer->outbox = (NetudpOutbox){0};
    for (uint32_t i = 0; i < NETUDP_INBOX_CHUNKS; i++) {
        free(peer->inbox.slots[i]);
        peer->inbox.slots[i] = nullptr;
    }
}
