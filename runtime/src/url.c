/* SPDX-License-Identifier: MIT */
/* The rules of a link that may open, and the one call into the platform that opens it. */
#include "shimmy/runtime/url.h"

#include "host/host_env.h"
#include "url_rules.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include <SDL3/SDL_video.h>

/** Answers the text after the http or https scheme and its two slashes, or NULL for any other start. */
static const char *after_scheme(const char *url)
{
    static const char plain[] = "http://";
    static const char secure[] = "https://";
    if (strncmp(url, plain, sizeof plain - 1) == 0) {
        return url + sizeof plain - 1;
    }
    if (strncmp(url, secure, sizeof secure - 1) == 0) {
        return url + sizeof secure - 1;
    }
    return NULL;
}

bool shimmy_runtime_url_allowed(const char *url)
{
    if (!url) {
        return false;
    }
    size_t length = 0;
    for (; url[length] != '\0'; length++) {
        const unsigned char byte = (unsigned char)url[length];
        const bool printable = byte > ' ' && byte <= '~';
        if (length == SHIMMY_RUNTIME_URL_MAX || !printable || strchr("\"<>\\^`{|}", byte)) {
            return false;
        }
    }
    const char *host = after_scheme(url);
    return host && *host != '\0' && !strchr("/?#:@", *host);
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

/** Names the part of the Emscripten library that the tab opener calls. */
EM_JS_DEPS(shimmy_url, "$UTF8ToString")

/** Opens a new tab that cannot reach this page. window.open answers null with noopener, so only a
 * thread without a window is a failure. */
EM_JS(int, shimmy_js_open_tab, (const char *url), {
    if (typeof window === "undefined")
        return 0;
    window.open(UTF8ToString(url), "_blank", "noopener,noreferrer");
    return 1;
})
static_assert(true, "ends the piece above as a declaration does");
#else
#include <SDL3/SDL_misc.h>
#endif

/** Answers whether no player watches this run. */
static bool unattended(void)
{
    if (shimmy_runtime_host_env_get(SHIMMY_RUNTIME_TESTBENCH_ENV, NULL)) {
        return true;
    }
    const char *driver = SDL_GetCurrentVideoDriver();
    return !driver || strcmp(driver, "dummy") == 0 || strcmp(driver, "offscreen") == 0;
}

ShimmyOpenUrl shimmy_runtime_open_url(const char *url)
{
    if (!shimmy_runtime_url_allowed(url)) {
        return SHIMMY_OPEN_URL_REFUSED;
    }
    if (unattended()) {
        return SHIMMY_OPEN_URL_SKIPPED;
    }
#ifdef __EMSCRIPTEN__
    return shimmy_js_open_tab(url) ? SHIMMY_OPEN_URL_OPENED : SHIMMY_OPEN_URL_FAILED;
#else
    return SDL_OpenURL(url) ? SHIMMY_OPEN_URL_OPENED : SHIMMY_OPEN_URL_FAILED;
#endif
}
