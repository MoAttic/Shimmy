/* SPDX-License-Identifier: MIT */
/* The one place where the page host meets JavaScript. Each piece does one thing to one value. What
 * the host does with them is C. A struct argument arrives as its address. */
#include "js.h"

#include <emscripten.h>

/** Names the parts of the Emscripten library that the pieces below call. */
EM_JS_DEPS(shimmy_js, "$UTF8ToString,$stringToNewUTF8")

/** Defines one piece of JavaScript. The assertion makes it end in a semicolon, as a declaration does. */
#define JS_PIECE(type, name, params, ...) EM_JS(type, name, params, __VA_ARGS__) static_assert(true)

/** The entry of every callback. */
EMSCRIPTEN_KEEPALIVE
void shimmy_js_run(JsCallback run, void *ctx, JsRef value, JsRef error)
{
    run(ctx, value, error);
}

/** Opens the table of values. Values of the running callback stand on a stack, and kept ones in a map
 * under negative names. */
JS_PIECE(void, js_enter, (JsThen first), {
    const stack = [undefined];
    const kept = new Map();
    let last = 0;
    const js = {
        thrown: undefined,
        result: undefined,
        get: (ref) => ref < 0 ? kept.get(ref) : stack[ref],
        put: (value) => stack.push(value) - 1,
        keep: (value) => {
            last -= 1;
            kept.set(last, value);
            return last;
        },
        drop: (ref) => kept.delete(ref),
        list: (args) => {
            const at = HEAPU32[args >>> 2] >>> 2;
            return Array.from(HEAP32.subarray(at, at + HEAP32[(args >>> 2) + 1]), (ref) => js.get(ref));
        },
        fail: (error) => error === undefined ? new Error("failed without a reason") : error,
        callback: (then) => {
            const run = HEAPU32[then >>> 2];
            const ctx = HEAPU32[(then >>> 2) + 1];
            return (value, error) => {
                const mark = stack.length;
                const outer = js.result;
                js.result = undefined;
                try {
                    _shimmy_js_run(run, ctx, js.put(value), error === undefined ? 0 : js.put(error));
                    return js.result;
                } finally {
                    js.result = outer;
                    stack.length = mark;
                }
            };
        },
        settle: (promise, then) => {
            const run = js.callback(then);
            promise.then((value) => run(value), (error) => run(undefined, js.fail(error)));
        },
        attempt: (action) => {
            js.thrown = undefined;
            try {
                return js.put(action());
            } catch (error) {
                js.thrown = js.fail(error);
                return 0;
            }
        },
    };
    Module["js"] = js;
    js.callback(first)();
});

/** Moves a value to the map of kept ones. */
JS_PIECE(JsRef, js_keep, (JsRef value), { return Module["js"].keep(Module["js"].get(value)); });

/** Deletes a kept value and clears its name. */
JS_PIECE(void, js_drop, (JsRef *kept), {
    Module["js"].drop(HEAP32[kept >>> 2]);
    HEAP32[kept >>> 2] = 0;
});

/** Puts globalThis on the stack. */
JS_PIECE(JsRef, js_global, (void), { return Module["js"].put(globalThis); });

/** Puts the module object on the stack. */
JS_PIECE(JsRef, js_module, (void), { return Module["js"].put(Module); });

/** Decodes a C string. */
JS_PIECE(JsRef, js_text, (const char *text), { return Module["js"].put(UTF8ToString(text)); });

/** Passes a number through. */
JS_PIECE(JsRef, js_number, (double number), { return Module["js"].put(number); });

/** Turns 0 and 1 into a boolean. */
JS_PIECE(JsRef, js_bool, (bool value), { return Module["js"].put(Boolean(value)); });

/** Makes a new empty object. */
JS_PIECE(JsRef, js_object, (void), { return Module["js"].put({}); });

/** Makes a new array of the listed values. */
JS_PIECE(JsRef, js_array, (JsArgs items), { return Module["js"].put(Module["js"].list(items)); });

/** Copies memory, so the array outlives a growth of it. */
JS_PIECE(JsRef, js_bytes, (const void *bytes, size_t count), {
    return Module["js"].put(HEAPU8.slice(bytes, bytes + count));
});

/** Marks the error as one the player can read. */
JS_PIECE(JsRef, js_error, (const char *message), {
    const error = new Error(UTF8ToString(message));
    error.name = "HostError";
    return Module["js"].put(error);
});

/** Joins a promise with its two functions. */
JS_PIECE(JsRef, js_deferred, (void), {
    const deferred = {};
    deferred.promise = new Promise((resolve, reject) => Object.assign(deferred, { resolve, reject }));
    return Module["js"].put(deferred);
});

/** Packs the arguments of each call into an array. */
JS_PIECE(JsRef, js_function, (JsThen then), {
    const run = Module["js"].callback(then);
    return Module["js"].put((...args) => run(args));
});

/** Leaves the answer for the function that is running. */
JS_PIECE(void, js_return, (JsRef value), { Module["js"].result = Module["js"].get(value); });

/** Reads a property and passes over null and undefined. */
JS_PIECE(JsRef, js_get, (JsRef object, const char *name), {
    const js = Module["js"];
    return js.put(js.get(object)?.[UTF8ToString(name)]);
});

/** Reads one place of an array. */
JS_PIECE(JsRef, js_item, (JsRef array, int index), { return Module["js"].put(Module["js"].get(array)?.[index]); });

/** Writes a property of an object. */
JS_PIECE(void, js_set, (JsRef object, const char *name, JsRef value), {
    const js = Module["js"];
    js.get(object)[UTF8ToString(name)] = js.get(value);
});

/** Asks with the in operator. */
JS_PIECE(bool, js_has, (JsRef object, const char *name), { return UTF8ToString(name) in Module["js"].get(object); });

/** Compares with strict equality. */
JS_PIECE(bool, js_same, (JsRef a, JsRef b), { return Module["js"].get(a) === Module["js"].get(b); });

/** Asks whether the value is truthy. */
JS_PIECE(bool, js_is_true, (JsRef value), { return Boolean(Module["js"].get(value)); });

/** Converts as Number does. */
JS_PIECE(double, js_to_number, (JsRef value), { return Number(Module["js"].get(value)); });

/** Encodes a value on the heap of the program. */
JS_PIECE(char *, js_to_text, (JsRef ref), {
    const value = Module["js"].get(ref);
    return value === undefined || value === null ? 0 : stringToNewUTF8(String(value));
});

/** Copies one part of an array into memory. */
JS_PIECE(size_t, js_read, (JsRef array, size_t offset, uint8_t *out, size_t cap), {
    const bytes = Module["js"].get(array).subarray(offset, offset + cap);
    HEAPU8.set(bytes, out);
    return bytes.length;
});

/** Calls a method and keeps what it throws. */
JS_PIECE(JsRef, js_call, (JsRef object, const char *method, JsArgs args), {
    const js = Module["js"];
    return js.attempt(() => js.get(object)[UTF8ToString(method)](...js.list(args)));
});

/** Reads what the last attempt threw. */
JS_PIECE(JsRef, js_thrown, (void), {
    const js = Module["js"];
    return js.thrown === undefined ? 0 : js.put(js.thrown);
});

/** Runs a constructor and keeps what it throws. */
JS_PIECE(JsRef, js_new, (const char *class_name, JsArgs args), {
    const js = Module["js"];
    return js.attempt(() => new globalThis[UTF8ToString(class_name)](...js.list(args)));
});

/** Calls a method inside a promise, so a throw fails it. */
JS_PIECE(void, js_async, (JsRef object, const char *method, JsArgs args, JsThen then), {
    const js = Module["js"];
    js.settle(new Promise((resolve) => resolve(js.get(object)[UTF8ToString(method)](...js.list(args)))), then);
});

/** Loads a module by its address. */
JS_PIECE(void, js_import, (const char *url, JsThen then), { Module["js"].settle(import(UTF8ToString(url)), then); });

/** Adds a listener that passes the event on. */
JS_PIECE(void, js_listen, (JsRef target, const char *type, JsListen how, JsThen then), {
    const js = Module["js"];
    const run = js.callback(then);
    const options = { capture: HEAPU8[how] !== 0 };
    if (HEAP32[(how >>> 2) + 1] !== 0)
        options.signal = js.get(HEAP32[(how >>> 2) + 1]);
    js.get(target).addEventListener(UTF8ToString(type), (event) => { run(event); }, options);
});
