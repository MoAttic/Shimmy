/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_NETUDP_H
#define SHIMMY_NETUDP_H

#include "motech/net.h"

/**
 * @module A Network plugin backend over real UDP sockets. It opens one IPv4 and one IPv6 socket,
 * proves the passphrase with CPace and seals every packet of a peer with ChaCha20-Poly1305.
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * One UDP transport.
 * @behavior Holds the sockets, the peers and the keys of one endpoint.
 * @invariant It is not safe to call from two threads at once.
 */
typedef struct ShimmyNetUdp ShimmyNetUdp;

/**
 * Creates a closed transport.
 * @behavior Writes a transport that opens no socket yet.
 * @invariant Returns MOTECH_ERR_INVALID on a null argument and MOTECH_ERR_NOMEM without memory.
 */
[[nodiscard]] int shimmy_netudp_create(ShimmyNetUdp **out);
/**
 * Destroys a transport.
 * @behavior Closes the transport, wipes its keys and frees it. A null transport is ignored.
 * @invariant The table taken from the transport is invalid afterwards.
 */
void shimmy_netudp_destroy(ShimmyNetUdp *transport);
/**
 * The Network plugin table of a transport.
 * @behavior Writes a table with the capabilities ENCRYPTED and DISCOVERY.
 * @invariant A null argument returns MOTECH_ERR_INVALID. The table lives as long as the transport.
 */
[[nodiscard]] int shimmy_netudp_api(ShimmyNetUdp *transport, MoTechNetApi *out);

#ifdef __cplusplus
}
#endif

#endif
