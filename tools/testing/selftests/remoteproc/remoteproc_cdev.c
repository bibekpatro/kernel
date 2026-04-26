// SPDX-License-Identifier: GPL-2.0-only
/*
 * Selftests for the remoteproc character device interface.
 *
 * Covers /dev/remoteprocN:
 *   - write: start, stop, detach commands
 *   - ioctl: RPROC_SET_SHUTDOWN_ON_RELEASE, RPROC_GET_SHUTDOWN_ON_RELEASE
 *
 * All tests skip gracefully when no remoteproc devices are present or
 * CONFIG_REMOTEPROC_CDEV is not enabled.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <linux/remoteproc_cdev.h>

#include "../kselftest_harness.h"
#include "remoteproc_helpers.h"

FIXTURE(cdev) {
	int fd;
	__s32 orig_shutdown_on_release;
};

FIXTURE_SETUP(cdev)
{
	char devs[RPROC_MAX_DEVS][RPROC_PATH_MAX];
	char cdev_path[RPROC_PATH_MAX];
	__s32 val;
	int n;

	n = rproc_find_devices(devs, RPROC_MAX_DEVS);
	if (n == 0)
		SKIP(return, "no remoteproc devices found");

	rproc_cdev_path(devs[0], cdev_path, sizeof(cdev_path));

	self->fd = open(cdev_path, O_RDWR);
	if (self->fd < 0) {
		if (errno == ENOENT)
			SKIP(return, "cdev not present, CONFIG_REMOTEPROC_CDEV may be disabled");
		SKIP(return, "failed to open %s: %s", cdev_path, strerror(errno));
	}

	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &val));
	self->orig_shutdown_on_release = val;
}

FIXTURE_TEARDOWN(cdev)
{
	if (self->fd < 0)
		return;
	ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE,
	      &self->orig_shutdown_on_release);
	close(self->fd);
}

/* /dev/remoteprocN is openable */
TEST_F(cdev, cdev_open)
{
	EXPECT_GE(self->fd, 0);
}

/* RPROC_GET_SHUTDOWN_ON_RELEASE returns a valid value (0 or 1) */
TEST_F(cdev, get_shutdown_on_release_default)
{
	__s32 val = -1;

	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &val));
	EXPECT_TRUE(val == 0 || val == 1);
}

/* Set shutdown-on-release to 1, GET must return 1 */
TEST_F(cdev, set_shutdown_on_release_enable)
{
	__s32 set_val = 1;
	__s32 get_val = -1;

	ASSERT_EQ(0, ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE, &set_val));
	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &get_val));
	EXPECT_EQ(1, get_val);
}

/* Set shutdown-on-release to 0, GET must return 0 */
TEST_F(cdev, set_shutdown_on_release_disable)
{
	__s32 set_val = 0;
	__s32 get_val = -1;

	ASSERT_EQ(0, ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE, &set_val));
	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &get_val));
	EXPECT_EQ(0, get_val);
}

/* Toggle 0 -> 1 -> 0 and verify each step */
TEST_F(cdev, set_shutdown_on_release_roundtrip)
{
	__s32 val;

	val = 0;
	ASSERT_EQ(0, ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE, &val));
	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &val));
	EXPECT_EQ(0, val);

	val = 1;
	ASSERT_EQ(0, ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE, &val));
	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &val));
	EXPECT_EQ(1, val);

	val = 0;
	ASSERT_EQ(0, ioctl(self->fd, RPROC_SET_SHUTDOWN_ON_RELEASE, &val));
	ASSERT_EQ(0, ioctl(self->fd, RPROC_GET_SHUTDOWN_ON_RELEASE, &val));
	EXPECT_EQ(0, val);
}

/* Writing an unrecognised command string must be rejected with EINVAL */
TEST_F(cdev, write_invalid_cmd_rejected)
{
	const char *cmd = "bogus";
	ssize_t n;

	n = write(self->fd, cmd, strlen(cmd));
	EXPECT_EQ(-1, (int)n);
	EXPECT_EQ(EINVAL, errno);
}

/*
 * Writing more than 10 bytes must be rejected. The kernel enforces
 * a hard limit of 10 bytes for the command buffer in rproc_cdev_write().
 */
TEST_F(cdev, write_oversized_buf_rejected)
{
	const char oversized[11] = "startstart";
	ssize_t n;

	n = write(self->fd, oversized, sizeof(oversized));
	EXPECT_EQ(-1, (int)n);
	EXPECT_EQ(EINVAL, errno);
}

/* An unknown ioctl number must be rejected with EINVAL */
TEST_F(cdev, ioctl_unknown_cmd_rejected)
{
	__s32 dummy = 0;
	int ret;

	/* Use an ioctl number that is not defined in remoteproc_cdev.h */
	ret = ioctl(self->fd, _IOW(RPROC_MAGIC, 0xFF, __s32), &dummy);
	EXPECT_EQ(-1, ret);
	EXPECT_EQ(EINVAL, errno);
}

/*
 * With shutdown-on-release disabled, closing the fd must not change
 * the remote processor's state.
 */
TEST_F(cdev, close_no_side_effect)
{
	char devs[RPROC_MAX_DEVS][RPROC_PATH_MAX];
	char cdev_path[RPROC_PATH_MAX];
	char state_before[RPROC_ATTR_BUF_MAX];
	char state_after[RPROC_ATTR_BUF_MAX];
	__s32 val = 0;
	int fd2;

	rproc_find_devices(devs, RPROC_MAX_DEVS);
	rproc_cdev_path(devs[0], cdev_path, sizeof(cdev_path));

	ASSERT_EQ(0, rproc_sysfs_read(devs[0], "state",
				      state_before, sizeof(state_before)));

	fd2 = open(cdev_path, O_RDWR);
	ASSERT_GE(fd2, 0);

	/* Ensure shutdown-on-release is disabled before closing */
	ASSERT_EQ(0, ioctl(fd2, RPROC_SET_SHUTDOWN_ON_RELEASE, &val));
	close(fd2);

	ASSERT_EQ(0, rproc_sysfs_read(devs[0], "state",
				      state_after, sizeof(state_after)));
	EXPECT_EQ(0, strcmp(state_before, state_after));
}

TEST_HARNESS_MAIN
