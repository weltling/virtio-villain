/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "rig/appliance.h"
#include "rig/cmdline.h"
#include "rig/guest.h"

static int read_smbios_value(const char *tag, const char *path, char *value, size_t size)
{
    FILE *stream = fopen(path, "r");
    if (!stream) {
        printf("%s-infra cannot read %s: errno=%d (%s)\n", tag,
               path, errno, strerror(errno));
        return 0;
    }
    int read = fgets(value, size, stream) != NULL;
    size_t length = strlen(value);
    int valid = read && length > 1 && value[length - 1] == '\n';
    if (fclose(stream) != 0)
        valid = 0;
    if (!valid) {
        printf("%s-infra missing or incomplete SMBIOS value: %s\n", tag, path);
        return 0;
    }
    value[length - 1] = '\0';
    return 1;
}

/* Return the value of a TAG.KEY=VALUE word, or NULL for any other word. */
static const char *option(const char *arg, const char *tag, const char *key)
{
    size_t tag_length = strlen(tag), key_length = strlen(key);
    if (strncmp(arg, tag, tag_length) || arg[tag_length] != '.' ||
        strncmp(arg + tag_length + 1, key, key_length) || arg[tag_length + 1 + key_length] != '=')
        return NULL;
    return arg + tag_length + key_length + 2;
}

int rig_appliance_main(int argc, char **argv, const struct rig_appliance *suite)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *tag = suite->tag;
    size_t tag_length = strlen(tag);
    if (argc == 2 && !strcmp(argv[1], "--list")) {
        rig_list_tests(suite);
        return 0;
    }
    if (!rig_guest_is_init()) {
        fprintf(stderr, "error: execute only as appliance /init; --list is safe on the host\n");
        return 2;
    }
    int ready = rig_guest_mounts(1, tag);
    char cmdline[4096] = {0};
    if (!rig_cmdline_read(cmdline, sizeof(cmdline))) {
        printf("%s-infra cannot read complete /proc/cmdline: errno=%d\n", tag, errno);
        ready = 0;
    }
    char *selection = NULL, *token = NULL, *shutdown = NULL, *config = NULL, *save;
    for (char *arg = strtok_r(cmdline, " \n", &save); arg;
         arg = strtok_r(NULL, " \n", &save)) {
        const char *value;
        if ((value = option(arg, tag, "tests"))) {
            if (selection)
                ready = 0;
            selection = (char *)value;
        } else if ((value = option(arg, tag, "run"))) {
            if (token)
                ready = 0;
            token = (char *)value;
        } else if ((value = option(arg, tag, "shutdown"))) {
            if (shutdown)
                ready = 0;
            shutdown = (char *)value;
        } else if ((value = option(arg, tag, "config"))) {
            if (config) {
                printf("%s-infra duplicate %s.config option\n", tag, tag);
                ready = 0;
            }
            config = (char *)value;
        }
    }
    char smbios_token[64] = {0}, smbios_suffix[34] = {0}, smbios_selection[34] = {0};
    if (config) {
        if (strcmp(config, "smbios") || token || selection) {
            printf("%s-infra invalid or mixed %s.config selection\n", tag, tag);
            ready = 0;
        } else {
            const char *allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
            if (read_smbios_value(tag, "/sys/class/dmi/id/product_serial",
                                  smbios_token, sizeof(smbios_token)) &&
                strlen(smbios_token) <= 32 &&
                read_smbios_value(tag, "/sys/class/dmi/id/product_version",
                                  smbios_suffix, sizeof(smbios_suffix)) &&
                !strncmp(smbios_suffix, tag, tag_length) && smbios_suffix[tag_length] == ':' &&
                strlen(smbios_token) + strlen(smbios_suffix + tag_length + 1) <= 63 - tag_length) {
                strcat(smbios_token, smbios_suffix + tag_length + 1);
            } else {
                smbios_token[0] = '\0';
            }
            if (*smbios_token &&
                strspn(smbios_token,
                       "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
                strlen(smbios_token)) {
                token = smbios_token;
            } else {
                printf("%s-infra invalid SMBIOS run token\n", tag);
                ready = 0;
            }
            if (read_smbios_value(tag, "/sys/class/dmi/id/product_sku",
                                  smbios_selection, sizeof(smbios_selection))) {
                int valid = 1;
                for (char *entry = smbios_selection; *entry; ++entry) {
                    if (*entry == '+')
                        *entry = ',';
                    else if (!strchr(allowed, *entry))
                        valid = 0;
                }
                if (!valid) {
                    printf("%s-infra invalid SMBIOS test selection\n", tag);
                    ready = 0;
                }
                selection = smbios_selection;
            } else {
                ready = 0;
            }
        }
    }
    if (shutdown && strcmp(shutdown, "host") && strcmp(shutdown, "poweroff")) {
        printf("%s-infra invalid %s.shutdown mode\n", tag, tag);
        ready = 0;
    }
    if (!token || !*token) {
        printf("%s-infra missing %s.run token: launch through the host runner\n", tag, tag);
        token = "missing";
        ready = 0;
    }
    struct utsname kernel;
    if (uname(&kernel) == 0)
        printf("%s-kernel %s %s\n", tag, kernel.release, kernel.version);
    rig_run_tests(suite, selection, token, ready);
    sync();
    if (shutdown && !strcmp(shutdown, "host")) {
        printf("%s-appliance-stop %s\n", tag, token);
        rig_guest_wait();
    }
    if (rig_guest_poweroff() != 0)
        printf("%s-infra poweroff failed errno=%d; supervisor must stop appliance\n", tag, errno);
    rig_guest_wait();
}
