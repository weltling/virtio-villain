/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_CATALOG_H
#define RIG_CATALOG_H

#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>

/* Suites append any additional catalog columns and the newline. */
static inline void rig_catalog_write(FILE *stream, const char *name,
                                      const char *description,
                                      const char *version, const char *section)
{
    fprintf(stream, "%s\t%s\t%s\t%s", name, description,
            version ? version : "", section ? section : "");
}

static inline int rig_catalog_terminal_width(int fd)
{
    struct winsize ws;
    if (ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return ws.ws_col;
    return 80;
}

/* The description width must be positive and includes the truncation marker. */
static inline void rig_catalog_pretty_write(FILE *stream, const char *name,
                                             const char *description,
                                             const char *version,
                                             const char *section,
                                             int name_width, int desc_width)
{
    if (strlen(description) <= (size_t)desc_width)
        fprintf(stream, "%-*s %-*s %s %s\n", name_width, name,
                desc_width, description, version, section);
    else
        fprintf(stream, "%-*s %.*s~ %s %s\n", name_width, name,
                desc_width - 1, description, version, section);
}

#endif
