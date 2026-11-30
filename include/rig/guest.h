/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_GUEST_H
#define RIG_GUEST_H

int rig_guest_is_init(void);
/* A NULL tag suppresses mount diagnostics. Returns 1 when all mounts succeed. */
int rig_guest_mounts(int include_dev, const char *tag);
int rig_guest_poweroff(void);
void rig_guest_shutdown(int status) __attribute__((noreturn));
void rig_guest_wait(void) __attribute__((noreturn));

#endif
