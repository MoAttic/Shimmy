/* SPDX-License-Identifier: MIT */
/* The picker rules on a fake Java side. */
#include "shimmy_pick_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    ShimmyPickFileAnswer answer;
    int state;
    int opens;
    const char *destination;
} FakeJava;

static void check(bool cond, const char *msg)
{
    if (!cond) {
        (void)fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static ShimmyPickFileAnswer fake_open(void *context, const char *destination)
{
    FakeJava *fake = context;
    fake->opens++;
    fake->destination = destination;
    return fake->answer;
}

static int fake_state(void *context)
{
    const FakeJava *fake = context;
    return fake->state;
}

static ShimmyPickFileOpen open_with(FakeJava *fake, const char *destination)
{
    const ShimmyPickFileJava java = {fake, fake_open, fake_state};
    return shimmy_pick_file_open(&java, destination);
}

static void test_good_destinations(void)
{
    static const char *const good[] = {"a", "original.bin", "media/disc 1.iso", ".hidden", "..a/b..", "..."};
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
        FakeJava fake = {.answer = SHIMMY_PICK_JAVA_OPENED};
        check(open_with(&fake, good[i]) == SHIMMY_PICK_FILE_OPENED, good[i]);
        check(fake.opens == 1 && strcmp(fake.destination, good[i]) == 0, "Java takes the path unchanged");
    }
}

static void test_bad_destinations(void)
{
    static const char *const bad[] = {NULL,   "",     "/data/x", "a/",   "a//b", ".",      "..",
                                      "./a",  "a/.",  "../a",    "a/..", "a/../b", "tab\there", "caf\xc3\xa9"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        FakeJava fake = {.answer = SHIMMY_PICK_JAVA_OPENED};
        check(open_with(&fake, bad[i]) == SHIMMY_PICK_FILE_BAD_DESTINATION, bad[i] ? bad[i] : "NULL");
        check(fake.opens == 0, "a refused path never reaches Java");
    }
}

static void test_java_answers(void)
{
    FakeJava busy = {.answer = SHIMMY_PICK_JAVA_BUSY};
    check(open_with(&busy, "a") == SHIMMY_PICK_FILE_BUSY, "busy");
    FakeJava failed = {.answer = SHIMMY_PICK_JAVA_FAILED};
    check(open_with(&failed, "a") == SHIMMY_PICK_FILE_UNAVAILABLE, "a failed call");
}

static void test_states(void)
{
    FakeJava fake = {0};
    const ShimmyPickFileJava java = {&fake, fake_open, fake_state};
    for (int state = SHIMMY_PICK_FILE_IDLE; state <= SHIMMY_PICK_FILE_FAILED; state++) {
        fake.state = state;
        check(shimmy_pick_file_state(&java) == (ShimmyPickFileState)state, "each Java number is its state");
    }
    static const int unknown[] = {-1, SHIMMY_PICK_FILE_FAILED + 1};
    for (size_t i = 0; i < sizeof unknown / sizeof *unknown; i++) {
        fake.state = unknown[i];
        check(shimmy_pick_file_state(&java) == SHIMMY_PICK_FILE_FAILED, "a failed call or unknown number");
    }
}

int main(void)
{
    test_good_destinations();
    test_bad_destinations();
    test_java_answers();
    test_states();
    return 0;
}
