/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "rig/pci.h"
#include "virtio/pci_hotplug.h"

static const char *root;

FILE *__real_fopen(const char *path, const char *mode);
DIR *__real_opendir(const char *path);

FILE *__wrap_fopen(const char *path, const char *mode)
{
    char redirected[8192];
    if (!strcmp(path, "/proc/cmdline")) {
        snprintf(redirected, sizeof(redirected), "%s/cmdline", root);
        path = redirected;
    } else if (!strncmp(path, "/sys/bus/pci/devices/", 21)) {
        snprintf(redirected, sizeof(redirected), "%s/%s", root, path + 21);
        path = redirected;
    }
    return __real_fopen(path, mode);
}

DIR *__wrap_opendir(const char *path)
{
    return __real_opendir(!strcmp(path, "/sys/bus/pci/devices") ? root : path);
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    root = argv[1];
    char slot[512];
    const char *skip = strcmp(argv[3], "-") ? argv[3] : NULL;
    int result = find_other_dev(VIRTIO_PCI_DEVICE_BLK, skip, slot, sizeof(slot));
    if (!strcmp(argv[2], "-"))
        assert(result == -1);
    else {
        assert(result == 0);
        assert(!strcmp(pci_slot_bdf(slot), argv[2]));
    }
    return 0;
}
