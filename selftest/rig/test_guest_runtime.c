/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/types.h>
#include <unistd.h>
#include "rig/guest.h"

static unsigned mounts;
static int fail_mount;
static pid_t process = 1;
static unsigned poweroffs;

pid_t __wrap_getpid(void)
{
    return process;
}

int __wrap_mount(const char *source, const char *target,
                 const char *filesystem, unsigned long flags, const void *data)
{
    static const char *paths[] = {"/proc", "/sys", "/dev"};
    static const char *types[] = {"proc", "sysfs", "devtmpfs"};
    assert(mounts < 3);
    assert(!strcmp(source, types[mounts]));
    assert(!strcmp(target, paths[mounts]));
    assert(!strcmp(filesystem, types[mounts]));
    assert(!flags && !data);
    mounts++;
    if (fail_mount && mounts == 1) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

int __wrap_reboot(int command)
{
    assert(command == RB_POWER_OFF);
    poweroffs++;
    errno = EPERM;
    return -1;
}

int main(void)
{
    assert(rig_guest_is_init());
    process = 2;
    assert(!rig_guest_is_init());
    assert(rig_guest_mounts(0, NULL) == 1 && mounts == 2);
    mounts = 0;
    assert(rig_guest_mounts(1, NULL) == 1 && mounts == 3);
    mounts = 0;
    fail_mount = 1;
    assert(rig_guest_mounts(1, "ex") == 0 && mounts == 3);
    mounts = 0;
    assert(rig_guest_mounts(0, NULL) == 0 && mounts == 2);
    assert(rig_guest_poweroff() == -1 && errno == EPERM && poweroffs == 1);
    puts("guest runtime host checks passed");
    return 0;
}
