/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "rig/io.h"

test_result_t rig_expect_ioctl(const char *tag, int fd, unsigned long request,
                              void *arg, const char *operation, int expected_errno)
{
    errno = 0;
    int rc = ioctl(fd, request, arg);
    int actual_errno = errno;
    if ((expected_errno == 0 && rc != 0) ||
        (expected_errno != 0 && (rc != -1 || actual_errno != expected_errno))) {
        printf("%s-fail %s:%d: %s: expected rc=%d errno=%d (%s), actual rc=%d errno=%d (%s)\n",
               tag, __FILE__, __LINE__, operation, expected_errno ? -1 : 0,
               expected_errno, strerror(expected_errno), rc, actual_errno,
               strerror(actual_errno));
        fflush(stdout);
        return TEST_FAIL;
    }
    return TEST_PASS;
}

test_result_t rig_close(const char *tag, int *fd, const char *operation)
{
    if (*fd < 0)
        return TEST_PASS;
    int owned = *fd;
    *fd = -1;
    if (close(owned) != 0) {
        printf("%s-fail %s:%d: %s: close(%d) expected 0, actual -1 errno=%d (%s)\n",
               tag, __FILE__, __LINE__, operation, owned, errno, strerror(errno));
        fflush(stdout);
        return TEST_FAIL;
    }
    return TEST_PASS;
}

test_result_t rig_check_fdv(const char *tag, int fd, int required_flags,
                           const char *operation, va_list args)
{
    int actual_errno = errno;
    int flags = -1;
    if (fd >= 0) {
        flags = fcntl(fd, F_GETFD);
        actual_errno = flags < 0 ? errno : 0;
    }
    if (flags >= 0 && (flags & required_flags) == required_flags)
        return TEST_PASS;
    printf("%s-fail %s:%d: ", tag, __FILE__, __LINE__);
    vprintf(operation, args);
    if (fd < 0)
        printf(": expected resource fd >= 0, actual %d errno=%d (%s)\n",
               fd, actual_errno, strerror(actual_errno));
    else if (required_flags == FD_CLOEXEC)
        printf(": fd=%d expected F_GETFD with FD_CLOEXEC, actual %d errno=%d\n",
               fd, flags, actual_errno);
    else
        printf(": fd=%d expected F_GETFD flags 0x%x, actual %d errno=%d\n",
               fd, required_flags, flags, actual_errno);
    fflush(stdout);
    return TEST_FAIL;
}
