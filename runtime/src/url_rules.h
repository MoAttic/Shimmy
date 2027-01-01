/* SPDX-License-Identifier: MIT */
/* The rules of a link that may open, shared by the opener of each platform. */
#ifndef SHIMMY_RUNTIME_URL_RULES_H
#define SHIMMY_RUNTIME_URL_RULES_H

#include <stdbool.h>

/** Answers whether url is a link that may open, by the rules at shimmy_runtime_open_url. */
bool shimmy_runtime_url_allowed(const char *url);

#endif
