/* SPDX-License-Identifier: MIT */
/* A library source, so the fixture has a name of its own to compare. */
const char *fixture_part_file(void);

const char *fixture_part_file(void)
{
    return __FILE__;
}
