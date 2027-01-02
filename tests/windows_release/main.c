/* SPDX-License-Identifier: MIT */
/* The stand-in program of the Windows release fixture. */
#include <stdio.h>

int main(void)
{
    return puts("release fixture") < 0;
}
