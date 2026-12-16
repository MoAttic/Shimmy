/* SPDX-License-Identifier: MIT */
#include "shimmy/desktop.h"

#include <stdio.h>

int main(void)
{
    char data_dir[1024];
    if (shimmy_desktop_user_data_dir("minimal-game", data_dir, sizeof data_dir))
        printf("Minimal Game launched cleanly (user data: %s)\n", data_dir);
    else
        printf("Minimal Game launched cleanly\n");
    return 0;
}
