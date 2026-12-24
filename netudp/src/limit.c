/* SPDX-License-Identifier: MIT */
#include "internal.h"

#include <string.h>

static constexpr uint64_t LIMIT_PERIOD_NS = 60000 * NETUDP_NS_PER_MS;

enum { IPV4_BYTES = 4, IPV6_NETWORK_BYTES = 8 };

MoTechNetAddress netudp_limit_source(const MoTechNetAddress *address) {
    MoTechNetAddress source = {.family = address->family};
    bool wide = address->family == MOTECH_NET_FAMILY_IPV6;
    memcpy(source.bytes, address->bytes, wide ? IPV6_NETWORK_BYTES : IPV4_BYTES);
    return source;
}

void netudp_limit_fail(NetudpLimiter *limiter, const MoTechNetAddress *address, uint64_t now_ns) {
    limiter->failures[limiter->next] = (NetudpFailure){
        .time_ns = now_ns,
        .source = netudp_limit_source(address),
    };
    limiter->next = (limiter->next + 1) % NETUDP_LIMIT_TOTAL;
    limiter->count += limiter->count < NETUDP_LIMIT_TOTAL ? 1u : 0u;
}

bool netudp_limit_reached(const NetudpLimiter *limiter, const MoTechNetAddress *address,
                          uint64_t now_ns) {
    MoTechNetAddress source = netudp_limit_source(address);
    uint32_t total = 0;
    uint32_t same = 0;
    for (uint32_t i = 0; i < limiter->count; i++) {
        const NetudpFailure *failure = &limiter->failures[i];
        if (now_ns - failure->time_ns >= LIMIT_PERIOD_NS) {
            continue;
        }
        total++;
        same += motech_net_address_equal(&failure->source, &source) ? 1u : 0u;
    }
    return total >= NETUDP_LIMIT_TOTAL || same >= NETUDP_LIMIT_ADDRESS;
}
