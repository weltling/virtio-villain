/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_IO_H
#define RIG_IO_H

#include <stdarg.h>
#include "rig/test.h"

test_result_t rig_expect_ioctl(const char *tag, int fd, unsigned long request,
                              void *arg, const char *operation, int expected_errno);
test_result_t rig_close(const char *tag, int *fd, const char *operation);
test_result_t rig_check_fdv(const char *tag, int fd, int required_flags,
                           const char *operation, va_list args);

#endif
