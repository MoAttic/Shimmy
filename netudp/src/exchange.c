/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include "monocypher.h"

/* The associated data of a side: its role, the other role, the wire version, a zero byte, the ABI
 * version and the id that it gave to the connection. */
enum { DATA_VERSION_AT = 2, DATA_ABI_AT = 4, DATA_ID_AT = 8, DATA_BYTES = 12 };

static const uint8_t CHANNEL_LABEL[] = {'m', 'o', 't', 'e', 'c', 'h', '.',
                                        'n', 'e', 't', '.', 'u', 'd', 'p'};

/** Writes the associated data of one side. */
static void write_data(uint8_t out[DATA_BYTES], bool host, uint32_t abi, uint32_t id) {
    out[0] = host ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
    out[1] = host ? MOTECH_NET_CLIENT : MOTECH_NET_HOST;
    out[DATA_VERSION_AT] = NETUDP_WIRE_VERSION;
    out[DATA_VERSION_AT + 1] = 0;
    netudp_put_u32(out + DATA_ABI_AT, abi);
    netudp_put_u32(out + DATA_ID_AT, id);
}

int netudp_exchange_share(const ShimmyNetUdp *net, const uint8_t sid[NETUDP_SID_BYTES],
                          uint8_t scalar[NETUDP_KEY_BYTES], uint8_t share[NETUDP_KEY_BYTES]) {
    int rc = netudp_random(scalar, NETUDP_KEY_BYTES);
    if (rc != MOTECH_OK) {
        return rc;
    }
    uint8_t generator[NETUDP_KEY_BYTES];
    netudp_cpace_generator((NetudpSpan){net->passphrase, net->passphrase_size},
                           (NetudpSpan){CHANNEL_LABEL, sizeof(CHANNEL_LABEL)},
                           (NetudpSpan){sid, NETUDP_SID_BYTES}, generator);
    crypto_x25519(share, scalar, generator);
    crypto_wipe(generator, sizeof(generator));
    return MOTECH_OK;
}

bool netudp_exchange_keys(const NetudpDeal *deal, const uint8_t scalar[NETUDP_KEY_BYTES],
                          const uint8_t theirs[NETUDP_KEY_BYTES], NetudpKeys *out) {
    uint8_t client_data[DATA_BYTES];
    uint8_t host_data[DATA_BYTES];
    write_data(client_data, false, deal->client_abi, deal->client_id);
    write_data(host_data, true, deal->host_abi, deal->host_id);
    NetudpTranscript transcript = {
        .sid = {deal->sid, sizeof(deal->sid)},
        .client_share = deal->client_share,
        .client_data = {client_data, sizeof(client_data)},
        .host_share = deal->host_share,
        .host_data = {host_data, sizeof(host_data)},
    };
    uint8_t isk[NETUDP_ISK_BYTES];
    bool valid = netudp_cpace_secret(scalar, theirs, &transcript, isk);
    if (valid) {
        netudp_cpace_keys(isk, &transcript, out);
    }
    crypto_wipe(isk, sizeof(isk));
    return valid;
}
