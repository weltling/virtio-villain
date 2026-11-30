/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_CMDLINE_H
#define RIG_CMDLINE_H

#include <stdio.h>
#include <string.h>

/*
 * Read the kernel command line into buf. Returns 1 only when the whole
 * line, including its trailing newline, fit into buf.
 */
static inline int rig_cmdline_read(char *buf, size_t size)
{
    FILE *stream = fopen("/proc/cmdline", "r");
    if (!stream)
        return 0;
    int complete = fgets(buf, (int)size, stream) && strchr(buf, '\n');
    fclose(stream);
    return complete;
}

/*
 * Copy the value of the first "key=value" word of cmdline into value.
 * Returns 1 when the key is present and its value fits.
 */
static inline int rig_cmdline_value(const char *cmdline, const char *key,
                                    char *value, size_t size)
{
    size_t key_length = strlen(key);
    for (const char *word = cmdline; *word; ) {
        word += strspn(word, " \n");
        size_t length = strcspn(word, " \n");
        if (length > key_length && !strncmp(word, key, key_length)
            && word[key_length] == '=') {
            size_t value_length = length - key_length - 1;
            if (value_length >= size)
                return 0;
            memcpy(value, word + key_length + 1, value_length);
            value[value_length] = '\0';
            return 1;
        }
        word += length;
    }
    return 0;
}

#endif
