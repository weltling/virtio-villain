/* SPDX-License-Identifier: Apache-2.0 */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rig/platform.h"

static int property(const char *node, const char *name, unsigned char *data,
                     size_t capacity, size_t *length)
{
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s/%s", node, name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    FILE *file = fopen(path, "rb");
    if (!file)
        return -1;
    *length = fread(data, 1, capacity, file);
    int extra = fgetc(file);
    int error = ferror(file) ? EIO : (extra != EOF ? EOVERFLOW : 0);
    if (fclose(file) != 0 && !error)
        error = errno;
    if (error) {
        errno = error;
        return -1;
    }
    return 0;
}

static uint64_t cells(const unsigned char *data, unsigned count)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < count * 4; i++)
        value = (value << 8) | data[i];
    return value;
}

static int cell_count(const char *node, const char *name, unsigned fallback)
{
    unsigned char data[4];
    size_t length;
    if (property(node, name, data, sizeof(data), &length) < 0)
        return errno == ENOENT ? (int)fallback : -1;
    if (length != sizeof(data) || cells(data, 1) < 1 || cells(data, 1) > 2) {
        errno = EOPNOTSUPP;
        return -1;
    }
    return cells(data, 1);
}

static int valid_resource(uint64_t base, uint64_t size)
{
    if (!size || size - 1 > UINT64_MAX - base) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int rig_dt_compatible(const char *node, const char *compatible)
{
    unsigned char data[4096];
    size_t length;
    if (property(node, "compatible", data, sizeof(data), &length) < 0)
        return -1;
    if (!length || data[length - 1]) {
        errno = EINVAL;
        return -1;
    }
    for (size_t offset = 0; offset < length; offset += strlen((char *)data + offset) + 1) {
        if (!strcmp((char *)data + offset, compatible))
            return 1;
    }
    return 0;
}

int rig_dt_resource(const char *root, const char *node, struct rig_resource *resource)
{
    char boundary[PATH_MAX], bus[PATH_MAX];
    if (!realpath(root, boundary) || !realpath(node, bus))
        return -1;
    size_t root_length = strlen(boundary);
    if (strncmp(bus, boundary, root_length) || bus[root_length] != '/') {
        errno = EINVAL;
        return -1;
    }
    *strrchr(bus, '/') = '\0';
    int address_cells = cell_count(bus, "#address-cells", 2);
    int size_cells = cell_count(bus, "#size-cells", 1);
    if (address_cells < 0 || size_cells < 0)
        return -1;
    unsigned char data[4096];
    size_t length;
    if (property(node, "reg", data, sizeof(data), &length) < 0)
        return -1;
    unsigned stride = (address_cells + size_cells) * 4;
    if (!length || length % stride) {
        errno = EINVAL;
        return -1;
    }
    struct rig_resource found = {
        .base = cells(data, address_cells),
        .size = cells(data + address_cells * 4, size_cells),
    };
    if (valid_resource(found.base, found.size) < 0)
        return -1;
    while (strcmp(bus, boundary)) {
        char parent[PATH_MAX];
        strcpy(parent, bus);
        *strrchr(parent, '/') = '\0';
        int parent_cells = cell_count(parent, "#address-cells", 2);
        if (parent_cells < 0 || property(bus, "ranges", data, sizeof(data), &length) < 0)
            return -1;
        stride = (address_cells + parent_cells + size_cells) * 4;
        if (length % stride) {
            errno = EINVAL;
            return -1;
        }
        int matched = !length;
        for (size_t offset = 0; offset < length; offset += stride) {
            uint64_t child = cells(data + offset, address_cells);
            uint64_t physical = cells(data + offset + address_cells * 4, parent_cells);
            uint64_t size = cells(data + offset + (address_cells + parent_cells) * 4,
                                   size_cells);
            if (found.base >= child && found.base - child < size &&
                found.size <= size - (found.base - child)) {
                uint64_t displacement = found.base - child;
                if (displacement > UINT64_MAX - physical) {
                    errno = EOVERFLOW;
                    return -1;
                }
                found.base = physical + displacement;
                matched = 1;
                break;
            }
        }
        if (!matched) {
            errno = ENODEV;
            return -1;
        }
        if ((parent_cells == 1 && found.base > UINT32_MAX) ||
            valid_resource(found.base, found.size) < 0) {
            errno = EOVERFLOW;
            return -1;
        }
        strcpy(bus, parent);
        address_cells = parent_cells;
        size_cells = cell_count(bus, "#size-cells", 1);
        if (size_cells < 0)
            return -1;
    }
    *resource = found;
    return 0;
}

int rig_platform_resource(const char *device, const char *iomem,
                           struct rig_resource *resource)
{
    char path[PATH_MAX], line[1024];
    const char *names[] = {"resource", "resources"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int n = snprintf(path, sizeof(path), "%s/%s", device, names[i]);
        if (n < 0 || (size_t)n >= sizeof(path)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        FILE *file = fopen(path, "r");
        if (!file) {
            if (errno == ENOENT)
                continue;
            return -1;
        }
        while (fgets(line, sizeof(line), file)) {
            unsigned long long start, end, flags;
            char extra;
            if (sscanf(line, "%llx %llx %llx %c", &start, &end, &flags, &extra) != 3 ||
                end < start || end - start == UINT64_MAX) {
                fclose(file);
                errno = EINVAL;
                return -1;
            }
            if ((flags & 0x200) && (start || end)) {
                *resource = (struct rig_resource){start, end - start + 1};
                return fclose(file);
            }
        }
        int error = ferror(file) ? EIO : 0;
        if (fclose(file) != 0 && !error)
            error = errno;
        if (error) {
            errno = error;
            return -1;
        }
    }
    const char *name = strrchr(device, '/');
    name = name ? name + 1 : device;
    FILE *file = fopen(iomem, "r");
    if (!file)
        return -1;
    while (fgets(line, sizeof(line), file)) {
        unsigned long long start, end;
        int offset = 0;
        if (sscanf(line, " %llx-%llx : %n", &start, &end, &offset) != 2 || !offset)
            continue;
        char *label = line + offset;
        size_t length = strlen(label);
        while (length && isspace((unsigned char)label[length - 1]))
            label[--length] = '\0';
        if (!strcmp(label, name)) {
            if (end < start || end - start == UINT64_MAX) {
                fclose(file);
                errno = EINVAL;
                return -1;
            }
            *resource = (struct rig_resource){start, end - start + 1};
            return fclose(file);
        }
    }
    int error = ferror(file) ? EIO : ENODEV;
    if (fclose(file) != 0)
        return -1;
    errno = error;
    return -1;
}
