/* SPDX-License-Identifier: MIT */
/* The part of emscripten.h a native test of a browser source needs: an EM_JS body becomes a
 * declaration, and the test defines the function. */
#ifndef SHIMMY_TEST_EMSCRIPTEN_H
#define SHIMMY_TEST_EMSCRIPTEN_H

#define EM_JS(ret, name, args, ...) ret name args;
#define EM_JS_DEPS(name, deps) static_assert(true, "")
#define EMSCRIPTEN_KEEPALIVE

#endif
