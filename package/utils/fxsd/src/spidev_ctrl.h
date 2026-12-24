/* SPDX-License-Identifier: GPL-2.0-or-later */
/* fxsd: the ProSLIC API's control and timer callbacks, over spidev + sysfs GPIO. */
#ifndef FXSD_SPIDEV_CTRL_H
#define FXSD_SPIDEV_CTRL_H

#include <stdint.h>
#include <stdio.h>

struct fxs_ctrl {
	int fd;                  /* /dev/spidevB.C */
	const char *reset_dir;   /* /sys/class/gpio/gpioN/direction (raw 0 = in reset) */
	int readonly;            /* --check: refuse every write and the reset line */
	FILE *trace;             /* --trace: every transaction, one line each */
};

int fxs_ctrl_open(struct fxs_ctrl *c, const char *spidev, const char *reset_gpio_dir, int readonly);
void fxs_trace_open(struct fxs_ctrl *c, const char *path);
void fxs_trace(struct fxs_ctrl *c, const char *op, int ch, int addr, int64_t val, const char *extra);

/* ProSLIC API callbacks (hCtrl = struct fxs_ctrl *, hTimer = struct fxs_ctrl * too). */
int fxs_reset(void *hCtrl, int in_reset);
int fxs_write_reg(void *hCtrl, uint8_t channel, uint8_t reg, uint8_t data);
uint8_t fxs_read_reg(void *hCtrl, uint8_t channel, uint8_t reg);
int fxs_write_ram(void *hCtrl, uint8_t channel, uint16_t addr, uint32_t data);
uint32_t fxs_read_ram(void *hCtrl, uint8_t channel, uint16_t addr);
int fxs_delay(void *hTimer, int ms);
int fxs_time_elapsed(void *hTimer, void *start, int *ms);
int fxs_get_time(void *hTimer, void *time);

/* Size of the time objects fxs_get_time fills (the caller provides the storage). */
#define FXS_TIME_SIZE 16

#endif
