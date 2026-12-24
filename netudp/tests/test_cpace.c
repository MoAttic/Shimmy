/* SPDX-License-Identifier: MIT */
#include "check.h"
#include "internal.h"

#include "monocypher.h"

/* The vectors of draft-irtf-cfrg-cpace-21, appendix B.1. The generators of other session ids, the
 * tags and the packet keys come from a separate implementation in plain integers that reproduces
 * the same draft vectors. */

static const char SID[] = "7e4b4791d6a8ef019b936c79fb7f2c57";
static const char CHANNEL[] = "0b415f696e69746961746f720b425f726573706f6e646572";
static const char GENERATOR[] = "d04bf6d41f6a289632a2e929fa29bebd51092512a7829fdde7d314b62f05a73f";
static const char SCALAR_A[] = "21b4f4bd9e64ed355c3eb676a28ebedaf6d8f17bdc365995b319097153044080";
static const char SHARE_A[] = "1d13c89278cdadd826f6d8d7f887701430f8380ddc17611cdd6dc989ce0c9f32";
static const char SCALAR_B[] = "848b0779ff415f0af4ea14df9dd1d3c29ac41d836c7808896c4eba19c51ac40a";
static const char SHARE_B[] = "248cccf6d5cdc3646f0ad593f9e6cef4e69d4945f8372e623512ecea32185623";
static const char ISK[] = "6e19b875f7a561d6b3ca3dbb9ef42ac55de3e717881018204b8922b4d5e53bb2"
                          "aa82c300bea7b65d2b671da71922ddf6472301b79bc270adfa8bf413285f2263";
static const char TAG_A[] = "214b05fed53d47d1ac815b42eae64cc68f93f2013db81db04cc9a4f12a1a5ca5"
                            "13cb2458c9071bbecf720556872de984260fdc2b576c8f5331c455de81bd22dd";
static const char TAG_B[] = "b792827dc20f93390415cba5f17cbdbb00556053ce74d334e16ffd52258c1320"
                            "36f933ece5527ca39ccd6d25ac7030c15b15ae6ee45b7665e5df9dc651ad9362";
static const char KEY_A[] = "0416e00c91e91946e834ee5d0171a9800842fd23c5df2a67469beb5ea7500a62";
static const char KEY_B[] = "ec5f5fef5eda8b153914c5bbf7018e1651d0c2dd0f174dfb2450765d1d7e3b24";

static const uint8_t PASSWORD[] = {'P', 'a', 's', 's', 'w', 'o', 'r', 'd'};
static const uint8_t DATA_A[] = {'A', 'D', 'a'};
static const uint8_t DATA_B[] = {'A', 'D', 'b'};

/** Checks the generator of the draft and of both halves of the field. */
static void test_generator(void) {
    /* Session ids of 16 equal bytes. Numbers 0, 3, 4, 5 and 7 give an element with bit 254 set. */
    static const char *const others[] = {
        "df6d2bb267d8ba2e78b03979dc2d6a01e3ffc99b6d54a1af8dee42fb32b89f22",
        "d192a7f0bfd60b3392f1c4ac48f8edf877c30a2fef80a8418fd26d247b2c0968",
        "14fd5465ff9f360b5256d3e81b7bfb9b56b936ef9dd3caa68d3d5f3220905026",
        "893509a851bbe436342fb942db2683eccd8bedfbf8b94b76216aef8fc27a9651",
        "8a8adb00d13f603118b1f533d25a198ee37c3cb9f46763af25668b769410862e",
        "53c20e130c542bca0947b714962bb1eae5e2c08a1cad90b1d81cca9887927242",
        "6b8062987ed1902153dafb0643d1a87b13efa0bd63c11d89c05438d969ee295f",
        "36debc1cea5b4ad74d82d085544605379e979a06ab55ffd1affcf5389b1aa055",
    };
    uint8_t channel[64];
    uint8_t sid[16];
    uint8_t out[NETUDP_KEY_BYTES];
    NetudpSpan ci = {channel, from_hex(CHANNEL, channel)};
    NetudpSpan id = {sid, from_hex(SID, sid)};
    netudp_cpace_generator((NetudpSpan){PASSWORD, sizeof(PASSWORD)}, ci, id, out);
    CHECK(equals_hex(out, GENERATOR));

    uint8_t longest[MOTECH_NET_PASSPHRASE_MAX_BYTES];
    memset(longest, 'a', sizeof(longest));
    netudp_cpace_generator((NetudpSpan){longest, sizeof(longest)}, ci, id, out);
    CHECK(equals_hex(out, "1acf31661820e67e99ef5a3a88cae1670e314af4cc69cee84c0daf9e7c196474"));
    netudp_cpace_generator((NetudpSpan){longest, 0}, ci, id, out);
    CHECK(equals_hex(out, "7bae19734324e304e6bf39cc7d67d88b8d96de950a52d47049b64ed08fa7af7d"));

    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        memset(sid, (int)i, sizeof(sid));
        netudp_cpace_generator((NetudpSpan){PASSWORD, sizeof(PASSWORD)}, ci, id, out);
        CHECK(equals_hex(out, others[i]));
    }
}

/** Shows that the library map alone misses the draft, so the fold before it is needed. */
static void test_library_map(void) {
    uint8_t element[NETUDP_KEY_BYTES];
    uint8_t out[NETUDP_KEY_BYTES];
    (void)from_hex("03998087bdb1a2617bbe25ef5a7c18cd4f84f902328701790958755ee4aed153", element);
    crypto_elligator_map(out, element);
    CHECK(!equals_hex(out, GENERATOR));
}

/** Checks both shares, the shared key, the tags and the packet keys. */
static void test_exchange(void) {
    uint8_t sid[16];
    uint8_t generator[NETUDP_KEY_BYTES];
    uint8_t scalar_a[NETUDP_KEY_BYTES];
    uint8_t scalar_b[NETUDP_KEY_BYTES];
    uint8_t share_a[NETUDP_KEY_BYTES];
    uint8_t share_b[NETUDP_KEY_BYTES];
    (void)from_hex(GENERATOR, generator);
    (void)from_hex(SCALAR_A, scalar_a);
    (void)from_hex(SCALAR_B, scalar_b);
    crypto_x25519(share_a, scalar_a, generator);
    crypto_x25519(share_b, scalar_b, generator);
    CHECK(equals_hex(share_a, SHARE_A));
    CHECK(equals_hex(share_b, SHARE_B));
    NetudpTranscript transcript = {
        .sid = {sid, from_hex(SID, sid)},
        .client_share = share_a,
        .client_data = {DATA_A, sizeof(DATA_A)},
        .host_share = share_b,
        .host_data = {DATA_B, sizeof(DATA_B)},
    };
    uint8_t isk_a[NETUDP_ISK_BYTES];
    uint8_t isk_b[NETUDP_ISK_BYTES];
    CHECK(netudp_cpace_secret(scalar_a, share_b, &transcript, isk_a));
    CHECK(netudp_cpace_secret(scalar_b, share_a, &transcript, isk_b));
    CHECK(equals_hex(isk_a, ISK));
    CHECK(equals_hex(isk_b, ISK));
    NetudpKeys keys;
    netudp_cpace_keys(isk_a, &transcript, &keys);
    CHECK(equals_hex(keys.client_tag, TAG_A));
    CHECK(equals_hex(keys.host_tag, TAG_B));
    CHECK(equals_hex(keys.client_key, KEY_A));
    CHECK(equals_hex(keys.host_key, KEY_B));
}

/** Checks the low order points and the unused top bit of appendix B.1.10. */
static void test_low_order(void) {
    static const char zero[] = "0000000000000000000000000000000000000000000000000000000000000000";
    static const struct {
        const char *point;
        const char *result;
    } cases[] = {
        {"0000000000000000000000000000000000000000000000000000000000000000", zero},
        {"0100000000000000000000000000000000000000000000000000000000000000", zero},
        {"ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", zero},
        {"5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157", zero},
        {"edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"daffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "d8e2c776bbacd510d09fd9278b7edcd25fc5ae9adfba3b6e040e8d3b71b21806"},
        {"eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"dbffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "c85c655ebe8be44ba9c0ffde69f2fe10194458d137f09bbff725ce58803cdb38"},
        {"d9ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "db64dafa9b8fdd136914e61461935fe92aa372cb056314e1231bc4ec12417456"},
        {"cdeb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b880",
         "e062dcd5376d58297be2618c7498f55baa07d7e03184e8aada20bca28888bf7a"},
        {"4c9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f11d7",
         "993c6ad11c4c29da9a56f7691fd0ff8d732e49de6250b6c2e80003ff4629a175"},
    };
    uint8_t scalar[NETUDP_KEY_BYTES];
    (void)from_hex("af46e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449aff", scalar);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t point[NETUDP_KEY_BYTES];
        uint8_t out[NETUDP_KEY_BYTES];
        (void)from_hex(cases[i].point, point);
        crypto_x25519(out, scalar, point);
        CHECK(equals_hex(out, cases[i].result));
        NetudpTranscript transcript = {
            .sid = {point, 0},
            .client_share = point,
            .client_data = {point, 0},
            .host_share = point,
            .host_data = {point, 0},
        };
        uint8_t isk[NETUDP_ISK_BYTES];
        bool valid = netudp_cpace_secret(scalar, point, &transcript, isk);
        CHECK(valid == (strcmp(cases[i].result, zero) != 0));
        CHECK(valid || (equals_hex(isk, zero) && equals_hex(isk + NETUDP_KEY_BYTES, zero)));
    }
}

/** Runs the whole exchange of both sides with fresh random values. */
static void test_sides_agree(void) {
    static ShimmyNetUdp host;
    static ShimmyNetUdp client;
    host.passphrase_size = client.passphrase_size = sizeof(PASSWORD);
    memcpy(host.passphrase, PASSWORD, sizeof(PASSWORD));
    memcpy(client.passphrase, PASSWORD, sizeof(PASSWORD));
    for (uint32_t round = 0; round < 2; round++) {
        NetudpDeal deal = {.client_abi = 1, .host_abi = 2, .client_id = 3, .host_id = 4};
        uint8_t client_scalar[NETUDP_KEY_BYTES];
        uint8_t host_scalar[NETUDP_KEY_BYTES];
        CHECK(netudp_exchange_share(&client, deal.sid, client_scalar, deal.client_share) == 0);
        CHECK(netudp_exchange_share(&host, deal.sid, host_scalar, deal.host_share) == 0);
        NetudpKeys at_client;
        NetudpKeys at_host;
        CHECK(netudp_exchange_keys(&deal, client_scalar, deal.host_share, &at_client));
        CHECK(netudp_exchange_keys(&deal, host_scalar, deal.client_share, &at_host));
        bool same = memcmp(&at_client, &at_host, sizeof(at_client)) == 0;
        CHECK(same == (round == 0));
        deal.host_abi++;
        CHECK(netudp_exchange_keys(&deal, host_scalar, deal.client_share, &at_host));
        CHECK(memcmp(&at_client, &at_host, sizeof(at_client)) != 0);
        client.passphrase[0] ^= 1; /* the second round guesses wrong */
    }
}

int main(void) {
    test_generator();
    test_library_map();
    test_exchange();
    test_low_order();
    test_sides_agree();
    return finish("test_cpace");
}
