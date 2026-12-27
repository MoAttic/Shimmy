/* SPDX-License-Identifier: MIT */
/* The part of emscripten.h a native test of a browser source needs: an EM_JS body becomes a
 * declaration, and the test defines the function. */
#ifndef SHIMMY_TEST_EMSCRIPTEN_H
#define SHIMMY_TEST_EMSCRIPTEN_H

#define EM_JS(ret, name, args, ...) ret name args;
#define EMSCRIPTEN_KEEPALIVE

#endif
