/* SPDX-License-Identifier: MIT */
/* Says the word it was built with. */
#include <stdio.h>

int main(void)
{
    return fputs(FIXTURE_WORD, stdout) < 0;
}
