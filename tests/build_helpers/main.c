/* SPDX-License-Identifier: MIT */
/* The names shimmy_map_source_paths gives the sources. */
#include <stdio.h>
#include <string.h>

const char *fixture_part_file(void);

int main(void)
{
    if (strcmp(__FILE__, "/src/fixture/main.c") != 0 || strcmp(fixture_part_file(), "/src/fixture/part.c") != 0) {
        (void)fprintf(stderr, "test_build_helpers: the sources are %s and %s\n", __FILE__, fixture_part_file());
        return 1;
    }
    printf("test_build_helpers: passed\n");
    return 0;
}
