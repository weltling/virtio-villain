/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "rig/guest.h"

int rig_guest_is_init(void)
{
    return getpid() == 1;
}

int rig_guest_mounts(int include_dev, const char *tag)
{
    const char *paths[] = {"/proc", "/sys", "/dev"};
    const char *types[] = {"proc", "sysfs", "devtmpfs"};
    int ready = 1;
    for (unsigned i = 0; i < (include_dev ? 3u : 2u); ++i) {
        if (mount(types[i], paths[i], types[i], 0, NULL) != 0) {
            if (tag)
                printf("%s-infra mount %s: expected 0, actual -1 errno=%d (%s)\n",
                       tag, paths[i], errno, strerror(errno));
            ready = 0;
        }
    }
    return ready;
}

int rig_guest_poweroff(void)
{
    return reboot(RB_POWER_OFF);
}

void rig_guest_shutdown(int status)
{
    fflush(stdout);
    sync();
    rig_guest_poweroff();
    _exit(status);
}

void rig_guest_wait(void)
{
    for (;;)
        pause();
}
