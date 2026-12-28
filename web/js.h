/* SPDX-License-Identifier: MIT */
#ifndef SHIMMY_WEB_JS_H
#define SHIMMY_WEB_JS_H

/* JavaScript values for C. A JsRef names one value of the page. A value lives until the callback that
 * made it returns, unless js_keep holds it. Every call below runs inside a callback, which js_enter
 * starts. */

#include <stddef.h>
#include <stdint.h>

typedef int JsRef;

/** The value undefined, and the answer when there is none. */
enum { JS_UNDEFINED = 0 };

/** Runs when an event, a call or a promise arrives. error is JS_UNDEFINED unless a promise failed. */
typedef void (*JsCallback)(void *ctx, JsRef value, JsRef error);

/** A callback and what it works on. */
typedef struct {
    JsCallback run;
    void *ctx;
} JsThen;

/** The arguments of a call. */
typedef struct {
    const JsRef *list;
    int count;
} JsArgs;

/** Makes the arguments of a call from JsRef values. */
#define JS_ARGS(...) \
    ((JsArgs){(const JsRef[]){__VA_ARGS__}, (int)(sizeof((const JsRef[]){__VA_ARGS__}) / sizeof(JsRef))})

/** The arguments of a call without any. */
static const JsArgs JS_NO_ARGS = {NULL, 0};

/** Opens the table of values and runs the first callback in it. */
void js_enter(JsThen first);

/** Holds a value past the end of the callback. js_drop lets it go. */
JsRef js_keep(JsRef value);
/** Lets a kept value go and clears the name. */
void js_drop(JsRef *kept);

/** Answers globalThis. */
JsRef js_global(void);
/** Answers the module object of this program. */
JsRef js_module(void);
/** Makes a string from UTF-8. */
JsRef js_text(const char *text);
/** Makes a number. */
JsRef js_number(double number);
/** Makes a boolean. */
JsRef js_bool(bool value);
/** Makes an empty object. */
JsRef js_object(void);
/** Makes an array. */
JsRef js_array(JsArgs items);
/** Copies bytes into a new Uint8Array. */
JsRef js_bytes(const void *bytes, size_t count);
/** Makes an Error with a message for the player. */
JsRef js_error(const char *message);
/** Makes a promise beside its resolve and reject functions. */
JsRef js_deferred(void);
/** Makes a function. The callback gets the array of its arguments and answers with js_return. */
JsRef js_function(JsThen then);
/** Sets what the function that is running answers. */
void js_return(JsRef value);

/** Reads a property. A property of null or undefined is undefined. */
JsRef js_get(JsRef object, const char *name);
/** Reads an item of an array. */
JsRef js_item(JsRef array, int index);
/** Sets a property. */
void js_set(JsRef object, const char *name, JsRef value);
/** Tells whether an object has a property, its own or an inherited one. */
bool js_has(JsRef object, const char *name);
/** Tells whether two values are the same. */
bool js_same(JsRef a, JsRef b);
/** Tells whether a value counts as true. */
bool js_is_true(JsRef value);
/** Reads a value as a number. */
double js_to_number(JsRef value);
/** Copies a value as UTF-8 text to the heap. The caller frees it. NULL for null and undefined. */
char *js_to_text(JsRef value);
/** Copies bytes of a Uint8Array. Answers how many there were. */
size_t js_read(JsRef array, size_t offset, uint8_t *out, size_t cap);

/** Calls a method. What it throws waits for js_thrown. */
JsRef js_call(JsRef object, const char *method, JsArgs args);
/** Answers what the last js_call or js_new threw, or JS_UNDEFINED. */
JsRef js_thrown(void);
/** Makes an object of a class of the page. */
JsRef js_new(const char *class_name, JsArgs args);
/** Calls a method and waits for its promise. A method that throws fails the promise. */
void js_async(JsRef object, const char *method, JsArgs args, JsThen then);
/** Loads an ES module and waits for it. */
void js_import(const char *url, JsThen then);

/** How an event listener is added. */
typedef struct {
    bool capture; /* Hears the event before the target does. */
    JsRef signal; /* An AbortSignal that takes the listener down, or JS_UNDEFINED. */
} JsListen;

/** Listens for an event. */
void js_listen(JsRef target, const char *type, JsListen how, JsThen then);

/** Sets a property to a text. */
static inline void js_set_text(JsRef object, const char *name, const char *text)
{
    js_set(object, name, js_text(text));
}

/** Sets a property to true or false. */
static inline void js_set_bool(JsRef object, const char *name, bool value)
{
    js_set(object, name, js_bool(value));
}

/** Copies a property as text. The caller frees it. NULL when it is not there. */
static inline char *js_get_text(JsRef object, const char *name)
{
    return js_to_text(js_get(object, name));
}

/** Reads a property as a number. */
static inline double js_get_number(JsRef object, const char *name)
{
    return js_to_number(js_get(object, name));
}

/** Reads how many items an array or a list has. */
static inline int js_length(JsRef list)
{
    return (int)js_get_number(list, "length");
}

/** Tells whether a property counts as true. */
static inline bool js_get_bool(JsRef object, const char *name)
{
    return js_is_true(js_get(object, name));
}

#endif
