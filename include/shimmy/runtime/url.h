/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_RUNTIME_URL_H
#define SHIMMY_RUNTIME_URL_H

/* Opens a web link in the player's own browser. No kit or game draws the page.
 *
 *   Linux, Windows, macOS  SDL_OpenURL, the default browser, with no shell
 *   Android (SDL game)     SDL_OpenURL, an ACTION_VIEW intent to the default browser, no WebView
 *   Browser build          window.open in a new tab with noopener and noreferrer
 *
 * Link shimmy_runtime. An Android NativeActivity game holds no SDL activity and is not served. */

/** The longest URL that opens, in bytes without the terminator. */
#define SHIMMY_RUNTIME_URL_MAX 2048

/** Set this variable to any value to keep a TestBench or other automated run from opening a browser.
 * TestBench does not set it on its own: a run passes it as an environment word. */
#define SHIMMY_RUNTIME_TESTBENCH_ENV "SHIMMY_TESTBENCH"

/** What a call did. */
typedef enum {
    /* The platform took the link. A browser build cannot learn that a popup blocker stopped the tab. */
    SHIMMY_OPEN_URL_OPENED,
    /* Not a link this function opens. */
    SHIMMY_OPEN_URL_REFUSED,
    /* A headless or TestBench run. Nothing started and nothing is wrong. */
    SHIMMY_OPEN_URL_SKIPPED,
    /* The platform could not open it. SDL_GetError names the cause outside a browser build. */
    SHIMMY_OPEN_URL_FAILED,
} ShimmyOpenUrl;

/** Opens url in the default browser. Call it from the main thread, in a browser build soon after a
 * click, touch or key press.
 *
 * url starts with "http://" or "https://" in lower case, names a host, is at most
 * SHIMMY_RUNTIME_URL_MAX bytes and holds printable ASCII only, without space and without
 * " < > \ ^ ` { | }. Percent encode anything else. NULL and "" are refused.
 *
 * A run is headless when SDL has no video driver or its driver is "dummy" or "offscreen". */
ShimmyOpenUrl shimmy_runtime_open_url(const char *url);

#endif
