/* SPDX-License-Identifier: MIT */
#include "relay.h"

#include "motech/conformance.h"

/* Runs the Network conformance checks of the engine over real sockets, one mode per process. */

static const char PASSPHRASE[] = "correct horse";
static const char WRONG[] = "correct hearse";

/** Prints a failed conformance check. */
static void print_line([[maybe_unused]] void *user, const char *line) {
    (void)fprintf(stderr, "%s\n", line);
}

/** Lets real time pass and moves the relay when there is one. */
static void elapse(void *user, uint64_t elapsed_ns) {
    enum { SLICES = 4 };
    for (int i = 0; i < SLICES; i++) {
        if (user != nullptr) {
            relay_pump(user);
        }
        pause_ns(elapsed_ns / SLICES);
    }
    if (user != nullptr) {
        relay_pump(user);
    }
}

/** A config with a passphrase. */
static MoTechNetConfig make_config(uint32_t role, uint32_t options, uint16_t port,
                                   const char *passphrase) {
    return (MoTechNetConfig){
        .table = MOTECH_TABLE_HEADER(MoTechNetConfig),
        .role = role,
        .options = options,
        .max_peers = 4,
        .port = port,
        .passphrase_size = (uint16_t)strlen(passphrase),
        .passphrase = passphrase,
    };
}

/** Runs the checks of one endpoint on a transport of its own. */
static void run_single(MoTechConformance *report) {
    ShimmyNetUdp *transport = nullptr;
    MoTechNetApi api;
    CHECK(shimmy_netudp_create(&transport) == MOTECH_OK);
    CHECK(shimmy_netudp_api(transport, &api) == MOTECH_OK);
    CHECK(motech_net_api_check(&api) == MOTECH_OK);
    CHECK(motech_conformance_net(report, &api) == MOTECH_OK);
    shimmy_netudp_destroy(transport);
}

/** Runs the checks of two endpoints. */
static void run_pair(MoTechConformance *report, uint32_t host_options, uint32_t family,
                     Relay *relay) {
    uint16_t port = free_port();
    CHECK(port != 0);
    uint16_t join_port = relay != nullptr ? relay_open(relay, port) : port;
    uint32_t client_options =
        family == MOTECH_NET_FAMILY_IPV6 ? MOTECH_NET_OPTION_IPV6 : MOTECH_NET_OPTION_IPV4;
    MoTechNetConfig host_config = make_config(MOTECH_NET_HOST, host_options, port, PASSPHRASE);
    MoTechNetConfig client_config = make_config(MOTECH_NET_CLIENT, client_options, 0, PASSPHRASE);
    MoTechNetConfig wrong_config = make_config(MOTECH_NET_CLIENT, client_options, 0, WRONG);
    ShimmyNetUdp *host = nullptr;
    ShimmyNetUdp *client = nullptr;
    MoTechNetApi host_api;
    MoTechNetApi client_api;
    CHECK(shimmy_netudp_create(&host) == MOTECH_OK);
    CHECK(shimmy_netudp_create(&client) == MOTECH_OK);
    CHECK(shimmy_netudp_api(host, &host_api) == MOTECH_OK);
    CHECK(shimmy_netudp_api(client, &client_api) == MOTECH_OK);
    MoTechConformanceLink link = {
        .host = &host_api,
        .client = &client_api,
        .host_config = &host_config,
        .client_config = &client_config,
        .wrong_config = &wrong_config,
        .address = local_host(family, join_port),
        .elapse = elapse,
        .user = relay,
    };
    CHECK(motech_conformance_net_link(report, &link) == MOTECH_OK);
    shimmy_netudp_destroy(client);
    shimmy_netudp_destroy(host);
    if (relay != nullptr) {
        relay_close(relay);
    }
}

int main(int argc, char **argv) {
    static Relay relay = {.loss = 10, .repeat = 5, .reorder = 10};
    const uint32_t both = MOTECH_NET_OPTION_IPV4 | MOTECH_NET_OPTION_IPV6;
    const char *mode = argc == 2 ? argv[1] : "";
    MoTechConformance report = {.log = print_line};
    if (strcmp(mode, "ipv4") == 0) {
        run_single(&report);
        run_pair(&report, MOTECH_NET_OPTION_IPV4, MOTECH_NET_FAMILY_IPV4, nullptr);
    } else if (strcmp(mode, "ipv6") == 0) {
        run_pair(&report, MOTECH_NET_OPTION_IPV6, MOTECH_NET_FAMILY_IPV6, nullptr);
    } else if (strcmp(mode, "dual") == 0) {
        run_pair(&report, both, MOTECH_NET_FAMILY_IPV6, nullptr);
    } else if (strcmp(mode, "faults") == 0) {
        run_pair(&report, both, MOTECH_NET_FAMILY_IPV4, &relay);
    } else {
        (void)fprintf(stderr, "usage: netudp_test_link ipv4|ipv6|dual|faults\n");
        return 2;
    }
    (void)printf("conformance %s: %u passed, %u failed\n", mode, report.passed, report.failed);
    CHECK(report.passed > 0 && report.failed == 0);
    return finish("test_link");
}
