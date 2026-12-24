/* SPDX-License-Identifier: MIT */
#include "base.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <iphlpapi.h>
#include <windows.h>
#include <bcrypt.h>

#include <stdlib.h>
#include <string.h>

enum {
    SOCKET_BUFFER_BYTES = 1 << 20,
    WINSOCK_MAJOR = 2,
    WINSOCK_MINOR = 2,
    ADAPTERS_FIRST_BYTES = 16384,
    ADAPTERS_TRIES = 4,
    IPV4_BITS = 32
};

static constexpr uint64_t NS_PER_SECOND = 1000000000;

/** A socket address of either family. */
typedef union NativeAddress {
    struct sockaddr any;
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
} NativeAddress;

int netudp_system_start(void) {
    WSADATA data;
    return WSAStartup(MAKEWORD(WINSOCK_MAJOR, WINSOCK_MINOR), &data) == 0 ? MOTECH_OK
                                                                          : MOTECH_ERR_IO;
}

void netudp_system_stop(void) {
    (void)WSACleanup();
}

int netudp_random(void *out, size_t size) {
    NTSTATUS status = BCryptGenRandom(nullptr, out, (ULONG)size, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return status >= 0 ? MOTECH_OK : MOTECH_ERR_IO;
}

uint64_t netudp_clock_ns([[maybe_unused]] void *self) {
    LARGE_INTEGER count;
    LARGE_INTEGER rate;
    (void)QueryPerformanceCounter(&count);
    (void)QueryPerformanceFrequency(&rate);
    uint64_t ticks = (uint64_t)count.QuadPart;
    uint64_t per_second = (uint64_t)rate.QuadPart;
    return ticks / per_second * NS_PER_SECOND + ticks % per_second * NS_PER_SECOND / per_second;
}

/** Converts an address record for the system and returns its size. */
static int to_native(const MoTechNetAddress *address, NativeAddress *out) {
    memset(out, 0, sizeof(*out));
    if (address->family == MOTECH_NET_FAMILY_IPV4) {
        out->v4.sin_family = AF_INET;
        out->v4.sin_port = htons(address->port);
        memcpy(&out->v4.sin_addr, address->bytes, sizeof(out->v4.sin_addr));
        return (int)sizeof(out->v4);
    }
    out->v6.sin6_family = AF_INET6;
    out->v6.sin6_port = htons(address->port);
    out->v6.sin6_scope_id = address->scope;
    memcpy(&out->v6.sin6_addr, address->bytes, sizeof(out->v6.sin6_addr));
    return (int)sizeof(out->v6);
}

/** Converts an address of the system to the canonical record. */
static MoTechNetAddress from_native(const NativeAddress *native) {
    MoTechNetAddress address = {0};
    if (native->any.sa_family == AF_INET) {
        address.family = MOTECH_NET_FAMILY_IPV4;
        address.port = ntohs(native->v4.sin_port);
        memcpy(address.bytes, &native->v4.sin_addr, sizeof(native->v4.sin_addr));
        return address;
    }
    address.family = MOTECH_NET_FAMILY_IPV6;
    address.port = ntohs(native->v6.sin6_port);
    address.scope = IN6_IS_ADDR_LINKLOCAL(&native->v6.sin6_addr) ? native->v6.sin6_scope_id : 0;
    memcpy(address.bytes, &native->v6.sin6_addr, sizeof(native->v6.sin6_addr));
    return address;
}

/** Turns on one integer option of a socket. */
static bool set_option(SOCKET handle, int level, int name, int value) {
    return setsockopt(handle, level, name, (const char *)&value, (int)sizeof(value)) == 0;
}

/** Sets the options of a new socket and binds it. */
static int prepare(SOCKET handle, uint32_t family, uint16_t port) {
    u_long nonblocking = 1;
    BOOL report_resets = FALSE;
    DWORD returned = 0;
    if (ioctlsocket(handle, (long)FIONBIO, &nonblocking) != 0 ||
        WSAIoctl(handle, SIO_UDP_CONNRESET, &report_resets, sizeof(report_resets), nullptr, 0,
                 &returned, nullptr, nullptr) != 0) {
        return MOTECH_ERR_IO;
    }
    bool wide = family == MOTECH_NET_FAMILY_IPV6;
    bool ready = wide ? set_option(handle, IPPROTO_IPV6, IPV6_V6ONLY, 1)
                      : set_option(handle, SOL_SOCKET, SO_BROADCAST, 1);
    ready = ready && set_option(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1) &&
            set_option(handle, SOL_SOCKET, SO_RCVBUF, SOCKET_BUFFER_BYTES) &&
            set_option(handle, SOL_SOCKET, SO_SNDBUF, SOCKET_BUFFER_BYTES);
    if (!ready) {
        return MOTECH_ERR_IO;
    }
    MoTechNetAddress local = {.family = (uint8_t)family, .port = port};
    NativeAddress native;
    int size = to_native(&local, &native);
    return bind(handle, &native.any, size) == 0 ? MOTECH_OK : MOTECH_ERR_IO;
}

int netudp_socket_open(NetudpSocket *out, uint32_t family, uint16_t port) {
    bool wide = family == MOTECH_NET_FAMILY_IPV6;
    SOCKET handle = socket(wide ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (handle == INVALID_SOCKET) {
        return MOTECH_ERR_IO;
    }
    int rc = prepare(handle, family, port);
    if (rc != MOTECH_OK) {
        (void)closesocket(handle);
        return rc;
    }
    *out = (NetudpSocket){.handle = (intptr_t)handle, .family = family};
    return MOTECH_OK;
}

void netudp_socket_close(NetudpSocket *used) {
    if (used->family != MOTECH_NET_FAMILY_NONE) {
        (void)closesocket((SOCKET)used->handle);
    }
    *used = (NetudpSocket){0};
}

int netudp_socket_address(const NetudpSocket *used, MoTechNetAddress *out) {
    NativeAddress native = {0};
    int size = (int)sizeof(native);
    if (getsockname((SOCKET)used->handle, &native.any, &size) != 0) {
        return MOTECH_ERR_IO;
    }
    *out = from_native(&native);
    return MOTECH_OK;
}

int netudp_socket_send(const NetudpSocket *used, const MoTechNetAddress *to, NetudpSpan data) {
    NativeAddress native;
    int size = to_native(to, &native);
    int sent =
        sendto((SOCKET)used->handle, (const char *)data.data, (int)data.size, 0, &native.any, size);
    if (sent != SOCKET_ERROR) {
        return MOTECH_OK;
    }
    int error = WSAGetLastError();
    return error == WSAEWOULDBLOCK || error == WSAENOBUFS ? MOTECH_ERR_FULL : MOTECH_ERR_IO;
}

/** Lists the adapters with their addresses. The caller frees the list, which is null when the
 * system has no address of the family. */
static int list_adapters(ULONG family, IP_ADAPTER_ADDRESSES **out) {
    *out = nullptr;
    ULONG size = ADAPTERS_FIRST_BYTES;
    for (int i = 0; i < ADAPTERS_TRIES; i++) {
        IP_ADAPTER_ADDRESSES *list = malloc(size);
        if (list == nullptr) {
            return MOTECH_ERR_NOMEM;
        }
        ULONG skip = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
        ULONG rc = GetAdaptersAddresses(family, skip, nullptr, list, &size);
        if (rc == NO_ERROR) {
            *out = list;
            return MOTECH_OK;
        }
        free(list);
        if (rc == ERROR_NO_DATA) {
            return MOTECH_OK;
        }
        if (rc != ERROR_BUFFER_OVERFLOW) {
            return MOTECH_ERR_IO;
        }
    }
    return MOTECH_ERR_IO;
}

/** Writes the target that reaches every host on the link of an adapter address. */
static bool link_target(const IP_ADAPTER_ADDRESSES *adapter,
                        const IP_ADAPTER_UNICAST_ADDRESS *unicast, uint16_t port,
                        MoTechNetAddress *out) {
    static const uint8_t all_nodes[] = {0xFF, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    NativeAddress native = {0};
    if (unicast->Address.lpSockaddr->sa_family == AF_INET) {
        if (unicast->OnLinkPrefixLength == 0 || unicast->OnLinkPrefixLength >= IPV4_BITS) {
            return false;
        }
        memcpy(&native.v4, unicast->Address.lpSockaddr, sizeof(native.v4));
        native.v4.sin_addr.s_addr |= htonl(UINT32_MAX >> unicast->OnLinkPrefixLength);
        *out = from_native(&native);
        out->port = port;
        return true;
    }
    memcpy(&native.v6, unicast->Address.lpSockaddr, sizeof(native.v6));
    if (!IN6_IS_ADDR_LINKLOCAL(&native.v6.sin6_addr)) {
        return false;
    }
    *out = (MoTechNetAddress){.family = MOTECH_NET_FAMILY_IPV6, .port = port};
    out->scope = adapter->Ipv6IfIndex;
    memcpy(out->bytes, all_nodes, sizeof(all_nodes));
    return true;
}

int netudp_socket_send_lan(const NetudpSocket *used, uint16_t port, NetudpSpan data) {
    bool wide = used->family == MOTECH_NET_FAMILY_IPV6;
    IP_ADAPTER_ADDRESSES *adapters = nullptr;
    int listed = list_adapters(wide ? AF_INET6 : AF_INET, &adapters);
    if (listed != MOTECH_OK) {
        return listed;
    }
    int result = MOTECH_ERR_NOT_FOUND;
    for (const IP_ADAPTER_ADDRESSES *a = adapters; a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        const IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress;
        for (; u != nullptr; u = u->Next) {
            MoTechNetAddress target;
            if (link_target(a, u, port, &target)) {
                int rc = netudp_socket_send(used, &target, data);
                result = result == MOTECH_OK ? MOTECH_OK : rc;
            }
        }
    }
    free(adapters);
    return result;
}

int netudp_socket_receive(const NetudpSocket *used, uint8_t *out, size_t capacity,
                          MoTechNetAddress *from, size_t *size) {
    NativeAddress native = {0};
    int native_size = (int)sizeof(native);
    int got =
        recvfrom((SOCKET)used->handle, (char *)out, (int)capacity, 0, &native.any, &native_size);
    if (got == SOCKET_ERROR) {
        if (WSAGetLastError() != WSAEMSGSIZE) {
            return 0;
        }
        got = (int)capacity; /* the rest was cut, and the caller refuses the full buffer */
    }
    *from = from_native(&native);
    *size = (size_t)got;
    return 1;
}
