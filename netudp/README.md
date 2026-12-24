<!-- SPDX-License-Identifier: MIT -->
# UDP Network Backend

A Network plugin for the MoTech engine over real UDP sockets. It builds on its own and changes no other part of the kit.

## Use

```c
ShimmyNetUdp *transport = nullptr;
MoTechNetApi api;
int rc = shimmy_netudp_create(&transport);
rc = rc == MOTECH_OK ? shimmy_netudp_api(transport, &api) : rc;
```

Open the table with `MOTECH_NET_OPTION_IPV4`, `MOTECH_NET_OPTION_IPV6` or both. Each family gets its own socket, and the IPv6 socket never takes IPv4 traffic. A family that the machine cannot open makes the open fail.

## Build

```sh
cmake -S netudp -B build-netudp -DMOTECH_SOURCE_DIR=/path/to/motech
cmake --build build-netudp
ctest --test-dir build-netudp --output-on-failure
```

It needs a C23 compiler and an engine source with ABI 2.0.

## Join

1. The client sends a packet padded to 1200 bytes. The host answers with a 44 byte cookie packet and stores nothing.
2. The client returns the cookie with its CPace share. The host answers with its own share.
3. The client proves the key, then the host proves it. Both sides report the connection only after the proof of the other side.

The exchange is CPACE-X25519-SHA512 from draft-irtf-cfrg-cpace-21. The associated data of each side holds both roles, the wire version, the ABI version and the connection id. An open match runs the same exchange with an empty passphrase.

An address gets 5 failed exchanges per minute and all addresses together get 30. The host then answers LIMITED. An exchange that the client abandons counts as failed. One IPv6 network of 64 bits counts as one address.

## Packets

Every packet of a peer is sealed with ChaCha20-Poly1305 from RFC 8439. Each direction has its own key. The nonce is a 64 bit counter that never repeats, and a window of 960 packets refuses replays. The header, the frame and the seal take 40 bytes.

## Vendored library

`vendor/monocypher` is Monocypher 4.0.2, unchanged and in the public domain. Its curve map reads 254 bits of a field element while CPace uses 255. `src/cpace.c` replaces an element with bit 254 set by its negative, which maps to the same point. The tests check this against the draft vectors.

## Limits

- A poll loop gets a 0 after 1024 datagrams even when more wait, so a flood cannot hold the caller.
- Addresses are numeric. There is no name lookup, relay or hole punching.
- The passphrase guards the join. It does not hide the address or the size of packets.
- A host with several addresses in one network must be joined at the address that its system uses for replies.
