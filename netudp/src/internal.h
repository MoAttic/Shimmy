/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_NETUDP_INTERNAL_H
#define SHIMMY_NETUDP_INTERNAL_H

#include "base.h"

/* The private seams of the exchange, the seal, the limits and the transport. */

/* ---- cpace.c ---- */

/** Both messages of one exchange. The client is party A and the host is party B. */
typedef struct NetudpTranscript {
    NetudpSpan sid;
    const uint8_t *client_share;
    NetudpSpan client_data;
    const uint8_t *host_share;
    NetudpSpan host_data;
} NetudpTranscript;

/** What an exchange gives: the proof of each side and the key of each direction. */
typedef struct NetudpKeys {
    uint8_t client_tag[NETUDP_TAG_BYTES];
    uint8_t host_tag[NETUDP_TAG_BYTES];
    uint8_t client_key[NETUDP_KEY_BYTES]; /* seals what the client sends */
    uint8_t host_key[NETUDP_KEY_BYTES];   /* seals what the host sends */
} NetudpKeys;

/** Computes the CPace generator of a passphrase, a channel identifier and a session id. */
void netudp_cpace_generator(NetudpSpan passphrase, NetudpSpan channel, NetudpSpan sid,
                            uint8_t out[NETUDP_KEY_BYTES]);
/** Computes the shared key of one side. Returns false when the other share is a low order point. */
bool netudp_cpace_secret(const uint8_t scalar[NETUDP_KEY_BYTES],
                         const uint8_t theirs[NETUDP_KEY_BYTES], const NetudpTranscript *transcript,
                         uint8_t isk[NETUDP_ISK_BYTES]);
/** Derives the confirmation tags and the packet keys from a shared key. */
void netudp_cpace_keys(const uint8_t isk[NETUDP_ISK_BYTES], const NetudpTranscript *transcript,
                       NetudpKeys *out);

/* ---- seal.c ---- */

/** The packet counters that arrived. */
typedef struct NetudpReplay {
    uint64_t next; /* newest counter plus 1, 0 for none */
    uint64_t bits[NETUDP_REPLAY_WORDS];
} NetudpReplay;

/** Seals a datagram in place. The header is authenticated and holds the counter. */
void netudp_seal(const uint8_t key[NETUDP_KEY_BYTES], uint8_t *packet, size_t size);
/** Opens a datagram in place. Returns false when any byte was changed. */
bool netudp_unseal(const uint8_t key[NETUDP_KEY_BYTES], uint8_t *packet, size_t size);
/** True when a counter is neither seen nor older than the window. */
bool netudp_replay_fresh(const NetudpReplay *replay, uint64_t counter);
/** Marks the counter of an authenticated packet. */
void netudp_replay_mark(NetudpReplay *replay, uint64_t counter);

/* ---- limit.c ---- */

/** One failed exchange. */
typedef struct NetudpFailure {
    uint64_t time_ns;
    MoTechNetAddress source;
} NetudpFailure;

/** The newest failed exchanges. */
typedef struct NetudpLimiter {
    NetudpFailure failures[NETUDP_LIMIT_TOTAL];
    uint32_t count;
    uint32_t next;
} NetudpLimiter;

/** The part of an address that one user controls: the IPv4 address or the IPv6 network of 64
 * bits, without the port. */
MoTechNetAddress netudp_limit_source(const MoTechNetAddress *address);
/** Records a failed exchange. */
void netudp_limit_fail(NetudpLimiter *limiter, const MoTechNetAddress *address, uint64_t now_ns);
/** True when an address may not try again now. */
bool netudp_limit_reached(const NetudpLimiter *limiter, const MoTechNetAddress *address,
                          uint64_t now_ns);

/* ---- the transport ---- */

/** The state of a peer. */
typedef enum NetudpState {
    NETUDP_JOIN_HELLO = 1, /* client: waits for CHALLENGE */
    NETUDP_JOIN_SHARE,     /* client: waits for ANSWER */
    NETUDP_JOIN_PROOF,     /* client: waits for ACCEPT */
    NETUDP_UP,
    NETUDP_CLOSING /* ended here, still sends its queued chunks */
} NetudpState;

/** The public values of one exchange. */
typedef struct NetudpDeal {
    uint8_t sid[NETUDP_SID_BYTES];
    uint8_t client_share[NETUDP_KEY_BYTES];
    uint8_t host_share[NETUDP_KEY_BYTES];
    uint32_t client_abi;
    uint32_t host_abi;
    uint32_t client_id;
    uint32_t host_id;
} NetudpDeal;

/** The secrets of a client that joins. */
typedef struct NetudpJoin {
    NetudpDeal deal;
    uint8_t scalar[NETUDP_KEY_BYTES];
    NetudpKeys keys;
    uint8_t packet[MOTECH_NET_MAX_PACKET_BYTES]; /* sent again until its answer arrives */
    size_t size;
} NetudpJoin;

/** An exchange that the host answered and the client has not proved yet. */
typedef struct NetudpPending {
    struct NetudpPending *next;
    MoTechNetAddress address;
    uint8_t nonce[NETUDP_NONCE_BYTES];
    uint32_t id;
    uint32_t client_id;
    uint64_t deadline_ns;
    bool refused; /* the reply is a REFUSE and the failure is counted */
    NetudpKeys keys;
    uint8_t reply[MOTECH_NET_COOKIE_BYTES + NETUDP_TAG_BYTES];
    size_t reply_size;
} NetudpPending;

/** One chunk of a reliable message, sent or received. */
typedef struct NetudpChunk {
    struct NetudpChunk *next;
    uint64_t sent_ns;
    uint32_t sequence;
    uint32_t sends;
    size_t size;
    uint8_t flags;
    bool acked;
    bool lost;
    uint8_t data[];
} NetudpChunk;

/** The reliable chunks on their way out, the oldest first. */
typedef struct NetudpOutbox {
    NetudpChunk *head;
    NetudpChunk *tail;
    uint32_t count;
    uint32_t next_sequence;
    double window; /* chunks allowed in flight */
    double threshold;
    uint64_t cut_ns;          /* time of the last window cut */
    uint64_t newest_acked_ns; /* send time of the newest chunk that arrived */
} NetudpOutbox;

/** The reliable chunks that arrived and wait for their message. */
typedef struct NetudpInbox {
    NetudpChunk *slots[NETUDP_INBOX_CHUNKS];
    uint32_t base; /* first chunk not handed out */
    uint32_t edge; /* first chunk missing */
    bool ack_due;
} NetudpInbox;

/** The measured link of a peer. */
typedef struct NetudpQuality {
    double rtt_ns;
    double rtt_spread_ns;
    double jitter_us;
    double loss;
    bool has_rtt;
    bool has_transit;
    uint32_t transit_us;
    uint64_t remote_next; /* from the last PONG */
    uint64_t remote_count;
} NetudpQuality;

/** One remote endpoint. */
typedef struct NetudpPeer {
    struct NetudpPeer *next;
    MoTechNetPeerId id;
    uint32_t remote_id;
    uint32_t state; /* NetudpState */
    MoTechNetAddress address;
    uint8_t nonce[NETUDP_NONCE_BYTES];
    uint8_t host_tag[NETUDP_TAG_BYTES];
    NetudpJoin *join;
    uint8_t send_key[NETUDP_KEY_BYTES];
    uint8_t receive_key[NETUDP_KEY_BYTES];
    uint64_t send_counter;
    NetudpReplay replay;
    uint64_t sequenced_next; /* counter of the newest SEQUENCED frame plus 1 */
    uint64_t deadline_ns;
    uint64_t resend_ns;
    uint64_t ping_ns;
    uint64_t last_receive_ns;
    uint64_t received_count;
    uint64_t bytes_sent;
    uint64_t bytes_received;
    NetudpOutbox outbox;
    NetudpInbox inbox;
    NetudpQuality quality;
} NetudpPeer;

/** One datagram that arrived. */
typedef struct NetudpDatagram {
    uint8_t *bytes;
    size_t size;
    MoTechNetAddress from;
    uint64_t now_ns;
} NetudpDatagram;

/** A frame to seal and send. */
typedef struct NetudpFrame {
    uint8_t kind; /* NetudpFrameKind */
    uint8_t flags;
    uint32_t value;
    NetudpSpan body;
} NetudpFrame;

/* A caller that polls until nothing waits gets a 0 after this many datagrams, so a flood can neither
 * hold it nor stop the timers. */
enum { NETUDP_DATAGRAMS_PER_DRAIN = 1024 };

struct ShimmyNetUdp {
    bool open;
    bool host;
    uint32_t max_peers;
    uint32_t last_id;
    uint32_t next_socket;
    uint32_t drained; /* datagrams taken since every timer ran */
    uint64_t serviced_ns;
    uint8_t cookie_secret[MOTECH_NET_COOKIE_SECRET_BYTES];
    uint8_t passphrase[MOTECH_NET_PASSPHRASE_MAX_BYTES];
    size_t passphrase_size;
    NetudpSocket sockets[2];
    NetudpPeer *peers;
    NetudpPeer *ready; /* the peer whose inbox may hold a whole message */
    NetudpPending *pendings;
    NetudpLimiter limiter;
    MoTechNetStats counters;
    MoTechNetEvent events[NETUDP_EVENTS_MAX];
    uint32_t event_count;
    uint32_t event_first;
    uint8_t packet[MOTECH_NET_MAX_PACKET_BYTES + 1]; /* one more byte shows an oversize datagram */
    uint8_t message[NETUDP_MESSAGE_CHUNKS * MOTECH_NET_MAX_PAYLOAD_BYTES];
};

/* ---- peer.c ---- */

/** Sends one datagram through the socket of its family and counts it. */
int netudp_transmit(ShimmyNetUdp *net, const MoTechNetAddress *to, NetudpSpan data);
/** Seals one frame for a peer and sends it. */
int netudp_send_frame(ShimmyNetUdp *net, NetudpPeer *peer, const NetudpFrame *frame);
/** Queues an event for poll. */
void netudp_push_event(ShimmyNetUdp *net, const MoTechNetEvent *event);
/** The next id of a peer or a pending exchange, never 0. */
uint32_t netudp_new_id(ShimmyNetUdp *net);
/** Adds a zeroed peer, or returns nullptr. */
NetudpPeer *netudp_peer_add(ShimmyNetUdp *net, uint32_t id, const MoTechNetAddress *address);
/** Unlinks a peer, wipes its keys and frees it. */
void netudp_peer_remove(ShimmyNetUdp *net, NetudpPeer *peer);
/** Reports the end of a peer and removes it. */
void netudp_peer_end(ShimmyNetUdp *net, NetudpPeer *peer, MoTechNetReason reason, uint32_t code);
/** Finds a peer by its id, or returns nullptr. */
NetudpPeer *netudp_peer_find(const ShimmyNetUdp *net, uint32_t id);
/** Finds a peer by the address and the nonce of its join, or returns nullptr. */
NetudpPeer *netudp_peer_by_nonce(const ShimmyNetUdp *net, const MoTechNetAddress *address,
                                 const uint8_t *nonce);
/** Counts the peers in the state UP. */
uint32_t netudp_peers_up(const ShimmyNetUdp *net);
/** Moves a peer to the state UP and reports CONNECT. */
void netudp_peer_up(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns);
/** Takes a sealed datagram. Returns 1 when it wrote a payload event. */
int netudp_peer_receive(ShimmyNetUdp *net, NetudpDatagram *datagram, MoTechNetEvent *out);
/** Runs the timers of every peer. Silence ends a peer only when `drained` is set. */
void netudp_peers_service(ShimmyNetUdp *net, uint64_t now_ns, bool drained);

/* ---- reliable.c ---- */

/** Splits a message into chunks and queues them. */
int netudp_outbox_push(NetudpPeer *peer, NetudpSpan message, uint8_t flags);
/** Sends new and lost chunks within the window. */
void netudp_outbox_flush(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns);
/** Takes the chunks that an ACK names. Returns false on a malformed ACK. */
bool netudp_outbox_ack(NetudpPeer *peer, uint32_t next, NetudpSpan map, uint64_t now_ns);
/** Stores a chunk that arrived. Returns false on a malformed chunk or without memory. */
bool netudp_inbox_store(NetudpPeer *peer, const NetudpFrame *frame);
/** Sends the ACK of a peer. */
void netudp_inbox_ack(ShimmyNetUdp *net, NetudpPeer *peer);
/** Hands out the next whole message of the ready peer, or ends the peer. Returns 1 for a message.
 */
int netudp_inbox_pop(ShimmyNetUdp *net, MoTechNetEvent *out);
/** Frees every chunk of a peer. */
void netudp_chunks_free(NetudpPeer *peer);
/** Adds a round trip sample. */
void netudp_quality_rtt(NetudpQuality *quality, double sample_ns);

/* ---- exchange.c ---- */

/** Draws a secret scalar and computes the CPace share for it. */
int netudp_exchange_share(const ShimmyNetUdp *net, const uint8_t sid[NETUDP_SID_BYTES],
                          uint8_t scalar[NETUDP_KEY_BYTES], uint8_t share[NETUDP_KEY_BYTES]);
/** Computes the keys of one side. Returns false when the other share is refused. */
bool netudp_exchange_keys(const NetudpDeal *deal, const uint8_t scalar[NETUDP_KEY_BYTES],
                          const uint8_t theirs[NETUDP_KEY_BYTES], NetudpKeys *out);

/* ---- join_client.c ---- */

/** Prepares the first packet of a join and sends it. */
int netudp_client_start(ShimmyNetUdp *net, NetudpPeer *peer, uint64_t now_ns);
/** Takes a handshake datagram on a client. */
void netudp_client_receive(ShimmyNetUdp *net, const NetudpDatagram *datagram);

/* ---- join_host.c ---- */

/** Takes a handshake datagram on a host. */
void netudp_host_receive(ShimmyNetUdp *net, const NetudpDatagram *datagram);
/** Ends the exchanges that nobody finished and counts them as failed. */
void netudp_host_service(ShimmyNetUdp *net, uint64_t now_ns);
/** Wipes and frees every pending exchange. */
void netudp_host_reset(ShimmyNetUdp *net);

#endif
