/* SPDX-License-Identifier: MIT */
/* The link opener on an SDL, an environment and a page that live in this file: the test links no SDL
 * and no browser starts. It builds once for desktop and Android and once for the browser. */
#include "shimmy/runtime/url.h"

#include "host/host_env.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_video.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            (void)fprintf(stderr, "%d failed %s\n", __LINE__, #expr);                              \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

/* The run the opener sees and what reached the platform. */
static struct {
    const char *driver;
    const char *testbench;
    bool platform_fails;
    int opens;
    char url[SHIMMY_RUNTIME_URL_MAX + 1];
} k;

const char *SDL_GetCurrentVideoDriver(void)
{
    return k.driver;
}

const char *shimmy_runtime_host_env_get(const char *name, void *userdata)
{
    (void)userdata;
    return strcmp(name, "SHIMMY_TESTBENCH") == 0 ? k.testbench : NULL;
}

/** Records a link that reached the platform. */
static bool platform_open(const char *url)
{
    k.opens++;
    const size_t length = strlen(url);
    CHECK(length < sizeof k.url);
    memcpy(k.url, url, length + 1);
    return !k.platform_fails;
}

#ifdef __EMSCRIPTEN__
int shimmy_js_open_tab(const char *url);

int shimmy_js_open_tab(const char *url)
{
    return platform_open(url);
}
#else
#include <SDL3/SDL_misc.h>

bool SDL_OpenURL(const char *url)
{
    return platform_open(url);
}
#endif

/** Starts a run a player watches. */
static void attended(void)
{
    memset(&k, 0, sizeof k);
    k.driver = "wayland";
}

/** Answers whether url was refused before it reached the platform. */
static bool refused(const char *url)
{
    attended();
    return shimmy_runtime_open_url(url) == SHIMMY_OPEN_URL_REFUSED && k.opens == 0;
}

/** Answers whether the platform got exactly url. */
static bool opened(const char *url)
{
    attended();
    return shimmy_runtime_open_url(url) == SHIMMY_OPEN_URL_OPENED && k.opens == 1 && strcmp(k.url, url) == 0;
}

/** Only well formed web links pass. */
static void test_rules(void)
{
    CHECK(opened("http://example.org"));
    CHECK(opened("https://example.org/a%20b?x=1&y=$(z);w='v'#part"));
    CHECK(opened("https://[::1]:8080/"));

    CHECK(refused(NULL));
    CHECK(refused(""));
    CHECK(refused("file:///etc/passwd"));
    CHECK(refused("javascript:alert(1)"));
    CHECK(refused("ftp://example.org"));
    CHECK(refused("HTTPS://example.org"));
    CHECK(refused(" https://example.org"));
    CHECK(refused("example.org"));
    CHECK(refused("http:/example.org"));
    CHECK(refused("https://"));
    CHECK(refused("https:///path"));
    CHECK(refused("https://?q"));

    static const char bad[] = " \t\r\n\x01\x1f\x7f\x80\xff\"<>\\^`{|}";
    for (size_t i = 0; i < sizeof bad - 1; i++) {
        char url[] = "https://example.org/?";
        url[sizeof url - 2] = bad[i];
        CHECK(refused(url));
    }
}

/** The longest link opens and one byte more is refused. */
static void test_length(void)
{
    static const char head[] = "https://example.org/";
    char url[SHIMMY_RUNTIME_URL_MAX + 2];
    memset(url, 'a', sizeof url);
    memcpy(url, head, sizeof head - 1);
    url[SHIMMY_RUNTIME_URL_MAX] = '\0';
    CHECK(opened(url));
    url[SHIMMY_RUNTIME_URL_MAX] = 'a';
    url[SHIMMY_RUNTIME_URL_MAX + 1] = '\0';
    CHECK(refused(url));
}

/** Answers whether a run with this driver and marker starts no browser. */
static bool skipped(const char *driver, const char *testbench)
{
    attended();
    k.driver = driver;
    k.testbench = testbench;
    return shimmy_runtime_open_url("https://example.org") == SHIMMY_OPEN_URL_SKIPPED && k.opens == 0;
}

/** Headless and TestBench runs skip, and a bad link is still refused there. */
static void test_unattended(void)
{
    CHECK(skipped(NULL, NULL));
    CHECK(skipped("dummy", NULL));
    CHECK(skipped("offscreen", NULL));
    CHECK(skipped("wayland", "1"));
    CHECK(skipped("android", ""));
    k.driver = "dummy";
    CHECK(shimmy_runtime_open_url("file:///x") == SHIMMY_OPEN_URL_REFUSED);
}

/** Every player platform reaches the platform call, and its failure is told. */
static void test_dispatch(void)
{
    static const char *const drivers[] = {"wayland", "x11", "windows", "cocoa", "android", "emscripten"};
    for (size_t i = 0; i < sizeof drivers / sizeof drivers[0]; i++) {
        attended();
        k.driver = drivers[i];
        CHECK(shimmy_runtime_open_url("https://example.org") == SHIMMY_OPEN_URL_OPENED && k.opens == 1);
    }
    attended();
    k.platform_fails = true;
    CHECK(shimmy_runtime_open_url("https://example.org") == SHIMMY_OPEN_URL_FAILED && k.opens == 1);
}

int main(void)
{
    test_rules();
    test_length();
    test_unattended();
    test_dispatch();
    (void)puts("runtime url tests passed");
    return 0;
}
