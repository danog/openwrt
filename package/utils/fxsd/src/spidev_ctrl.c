// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * fxsd: ProSLIC (Si3228x) control interface over spidev, our own implementation of the SPI
 * framing MediaTek's GPL glue (proslic_sys_spi.c, 8-bit words, 4-byte transfers, RAM block
 * access) uses on this board:
 *   register read:  1 CS cycle: tx [0x60|chan, reg], then rx 2 bytes; the value is rx[0]
 *   register write: 1 CS cycle: [0x20|chan, reg, val, val]   (broadcast: 0x80|0x20)
 *   RAM write:      wait RAM idle; 1 CS cycle of 24 bytes = 6 register writes
 *                   RAM_HI(5)=(addr>>3)&0xE0, D0(6)=data<<3, D1(7)=data>>5, D2(8)=data>>13,
 *                   D3(9)=data>>21, RAM_LO(10)=addr&0xFF; then wait RAM idle
 *   RAM read:       wait idle; write RAM_HI, write RAM_LO; wait idle; read D3,D2,D1,D0; >>3
 *   RAM idle:       register 4 (RAMSTAT) bit 0 clear; polled with 5 ms sleeps, up to 1000 times
 *   chan:           channel 0 -> 0x00, channel 1 -> 0x10
 * Reset: raw GPIO low = SLIC in reset (MediaTek: gpio_direction_output(gpio, in_reset == 0)).
 *
 * Trace (--trace FILE / FXSD_TRACE), one line per event, flushed:
 *   <monotonic µs> <op> <chan|B|-> <addr|-> <value|-> [extra]
 *   API level: RR (register read, value = result), RW, MR (RAM read, result), MW, RESET (value
 *   1 = assert, 0 = release), DELAY (value = ms). Raw level: SPI (addr = CS cycle length,
 *   extra = tx hex [/ rx hex]), one per chip-select cycle, in order: replaying the SPI lines
 *   reproduces the init byte for byte, the API lines say what each group of frames meant.
 */
#include "spidev_ctrl.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/spi/spidev.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define CW_RD    0x60
#define CW_WR    0x20
#define CW_BCAST 0x80
#define BCAST_CHANNEL 0xFF

#define REG_RAM_STAT 4
#define REG_RAM_HI   5
#define REG_RAM_D0   6
#define REG_RAM_D1   7
#define REG_RAM_D2   8
#define REG_RAM_D3   9
#define REG_RAM_LO   10
#define RAM_HI(a)    ((uint8_t)(((a) >> 3) & 0xE0))

#define RAM_WAIT_TRIES 1000
#define SPI_HZ 4000000
#define SPI_OK  0
#define SPI_NOK 8 /* PROSLIC_SPI_NOK: what the API calls SPI_FAIL */

static const uint8_t chan_addr[2] = {0x00, 0x10};

static uint64_t now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
}

void fxs_trace_open(struct fxs_ctrl *c, const char *path)
{
	if (!path || !*path)
		return;
	c->trace = fopen(path, "a");
	if (!c->trace) {
		fprintf(stderr, "fxsd: trace %s: %s\n", path, strerror(errno));
		exit(1);
	}
	fprintf(c->trace, "# fxsd SPI trace: <µs> <op> <chan> <addr> <value> [extra]\n");
	fflush(c->trace);
}

void fxs_trace(struct fxs_ctrl *c, const char *op, int ch, int addr, int64_t val, const char *extra)
{
	char chs[12], ads[16], vals[24];

	if (!c->trace)
		return;
	if (ch < 0)
		strcpy(chs, "-");
	else if (ch == BCAST_CHANNEL)
		strcpy(chs, "B");
	else
		snprintf(chs, sizeof(chs), "%d", ch);
	if (addr < 0)
		strcpy(ads, "-");
	else
		snprintf(ads, sizeof(ads), "0x%x", addr);
	if (val < 0)
		strcpy(vals, "-");
	else
		snprintf(vals, sizeof(vals), "0x%" PRIx64, val);
	fprintf(c->trace, "%" PRIu64 " %s %s %s %s%s%s\n", now_us(), op, chs, ads, vals,
		extra ? " " : "", extra ? extra : "");
	fflush(c->trace);
}

static void hex(char *out, const uint8_t *b, int n)
{
	for (int i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", b[i]);
	out[2 * n] = '\0';
}

/* One chip-select cycle: send tx (ntx bytes), then, if nrx, read nrx bytes into rx. */
static int xfer(struct fxs_ctrl *c, int ch, const uint8_t *tx, int ntx, uint8_t *rx, int nrx)
{
	struct spi_ioc_transfer t[2];
	int n = 1, rc;

	memset(t, 0, sizeof(t));
	t[0].tx_buf = (uintptr_t)tx;
	t[0].len = ntx;
	t[0].speed_hz = SPI_HZ;
	t[0].bits_per_word = 8;
	if (nrx) {
		t[1].rx_buf = (uintptr_t)rx;
		t[1].len = nrx;
		t[1].speed_hz = SPI_HZ;
		t[1].bits_per_word = 8;
		n = 2;
	}
	rc = ioctl(c->fd, SPI_IOC_MESSAGE(n), t);
	if (c->trace) {
		char txh[2 * 32 + 1], rxh[2 * 8 + 1], extra[96];

		hex(txh, tx, ntx);
		if (nrx) {
			hex(rxh, rx, nrx);
			snprintf(extra, sizeof(extra), "%s/%s%s", txh, rxh, rc < 0 ? " ERR" : "");
		} else {
			snprintf(extra, sizeof(extra), "%s%s", txh, rc < 0 ? " ERR" : "");
		}
		fxs_trace(c, "SPI", ch, ntx + nrx, -1, extra);
	}
	if (rc < 0) {
		fprintf(stderr, "fxsd: spi: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

int fxs_ctrl_open(struct fxs_ctrl *c, const char *spidev, const char *reset_gpio_dir, int readonly)
{
	uint8_t mode = SPI_MODE_3, bits = 8;
	uint32_t hz = SPI_HZ;

	memset(c, 0, sizeof(*c));
	c->reset_dir = reset_gpio_dir;
	c->readonly = readonly;
	c->fd = open(spidev, O_RDWR | O_CLOEXEC);
	if (c->fd < 0) {
		fprintf(stderr, "fxsd: %s: %s\n", spidev, strerror(errno));
		return -1;
	}
	if (ioctl(c->fd, SPI_IOC_WR_MODE, &mode) < 0 || ioctl(c->fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
	    ioctl(c->fd, SPI_IOC_WR_MAX_SPEED_HZ, &hz) < 0) {
		fprintf(stderr, "fxsd: %s setup: %s\n", spidev, strerror(errno));
		close(c->fd);
		return -1;
	}
	return 0;
}

static uint8_t cw(uint8_t channel, uint8_t op)
{
	if (channel == BCAST_CHANNEL)
		return CW_BCAST | op;
	return chan_addr[channel & 1] | op;
}

static uint8_t raw_read(struct fxs_ctrl *c, uint8_t channel, uint8_t reg)
{
	uint8_t tx[2] = {cw(channel, CW_RD), reg}, rx[2] = {0xFF, 0xFF};

	if (channel == BCAST_CHANNEL || channel > 1) {
		fprintf(stderr, "fxsd: read of register %u on channel %u refused\n", reg, channel);
		return 0xFF;
	}
	if (xfer(c, channel, tx, 2, rx, 2) < 0)
		return 0xFF;
	return rx[0];
}

static int raw_write(struct fxs_ctrl *c, uint8_t channel, uint8_t reg, uint8_t data)
{
	uint8_t tx[4] = {cw(channel, CW_WR), reg, data, data};

	if (c->readonly) {
		fprintf(stderr, "fxsd: --check: write of register %u refused\n", reg);
		return -1;
	}
	if (channel != BCAST_CHANNEL && channel > 1)
		return -1;
	return xfer(c, channel, tx, 4, NULL, 0);
}

static int wait_ram(struct fxs_ctrl *c, uint8_t channel)
{
	for (int i = 0; i <= RAM_WAIT_TRIES; i++) {
		uint8_t busy = raw_read(c, channel, REG_RAM_STAT) & 1;

		if (!busy)
			return 0;
		usleep(5000);
	}
	fprintf(stderr, "fxsd: RAM access on channel %u timed out\n", channel);
	return -1;
}

int fxs_reset(void *hCtrl, int in_reset)
{
	struct fxs_ctrl *c = hCtrl;
	/* "high"/"low" set direction and level at once, without a glitch to the other level. */
	const char *v = in_reset ? "low" : "high";
	int fd, rc = 0;

	fxs_trace(c, "RESET", -1, -1, in_reset ? 1 : 0, NULL);
	if (c->readonly) {
		fprintf(stderr, "fxsd: --check: reset line untouched\n");
		return 0;
	}
	fd = open(c->reset_dir, O_WRONLY | O_CLOEXEC);
	if (fd < 0 || write(fd, v, strlen(v)) < 0) {
		fprintf(stderr, "fxsd: reset gpio %s: %s\n", c->reset_dir, strerror(errno));
		rc = -1;
	}
	if (fd >= 0)
		close(fd);
	return rc;
}

uint8_t fxs_read_reg(void *hCtrl, uint8_t channel, uint8_t reg)
{
	struct fxs_ctrl *c = hCtrl;
	uint8_t v = raw_read(c, channel, reg);

	fxs_trace(c, "RR", channel, reg, v, NULL);
	return v;
}

int fxs_write_reg(void *hCtrl, uint8_t channel, uint8_t reg, uint8_t data)
{
	struct fxs_ctrl *c = hCtrl;

	fxs_trace(c, "RW", channel, reg, data, NULL);
	return raw_write(c, channel, reg, data) < 0 ? SPI_NOK : SPI_OK;
}

int fxs_write_ram(void *hCtrl, uint8_t channel, uint16_t addr, uint32_t data)
{
	struct fxs_ctrl *c = hCtrl;
	static const uint8_t regs[6] = {REG_RAM_HI, REG_RAM_D0, REG_RAM_D1, REG_RAM_D2, REG_RAM_D3, REG_RAM_LO};
	uint8_t vals[6], blk[24], ch = channel;

	fxs_trace(c, "MW", channel, addr, data, NULL);
	if (c->readonly) {
		fprintf(stderr, "fxsd: --check: RAM write refused\n");
		return SPI_NOK;
	}
	if (channel == BCAST_CHANNEL)
		ch = 0; /* RAM-idle polls need a real channel; the writes themselves are broadcast */
	if (wait_ram(c, ch) < 0)
		return SPI_NOK;
	vals[0] = RAM_HI(addr);
	vals[1] = (uint8_t)(data << 3);
	vals[2] = (uint8_t)(data >> 5);
	vals[3] = (uint8_t)(data >> 13);
	vals[4] = (uint8_t)(data >> 21);
	vals[5] = (uint8_t)(addr & 0xFF);
	for (int i = 0; i < 6; i++) {
		blk[4 * i] = cw(channel, CW_WR);
		blk[4 * i + 1] = regs[i];
		blk[4 * i + 2] = blk[4 * i + 3] = vals[i];
	}
	if (xfer(c, channel, blk, 24, NULL, 0) < 0)
		return SPI_NOK;
	return wait_ram(c, ch) < 0 ? SPI_NOK : SPI_OK;
}

uint32_t fxs_read_ram(void *hCtrl, uint8_t channel, uint16_t addr)
{
	struct fxs_ctrl *c = hCtrl;
	uint32_t d;

	if (channel > 1) {
		fxs_trace(c, "MR", channel, addr, -1, "refused");
		return 0xFFFFFFFF;
	}
	if (wait_ram(c, channel) < 0)
		goto fail;
	if (raw_write(c, channel, REG_RAM_HI, RAM_HI(addr)) < 0 ||
	    raw_write(c, channel, REG_RAM_LO, (uint8_t)(addr & 0xFF)) < 0) {
		/* --check: a RAM read needs two register writes; refuse it. */
		goto fail;
	}
	if (wait_ram(c, channel) < 0)
		goto fail;
	d = raw_read(c, channel, REG_RAM_D3);
	d = (d << 8) | raw_read(c, channel, REG_RAM_D2);
	d = (d << 8) | raw_read(c, channel, REG_RAM_D1);
	d = (d << 8) | raw_read(c, channel, REG_RAM_D0);
	d >>= 3;
	fxs_trace(c, "MR", channel, addr, d, NULL);
	return d;
fail:
	fxs_trace(c, "MR", channel, addr, -1, "failed");
	return 0xFFFFFFFF;
}

int fxs_delay(void *hTimer, int ms)
{
	struct fxs_ctrl *c = hTimer;
	struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};

	fxs_trace(c, "DELAY", -1, -1, ms, NULL);
	while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
		;
	return 0;
}

int fxs_get_time(void *hTimer, void *time)
{
	(void)hTimer;
	if (time)
		clock_gettime(CLOCK_MONOTONIC, (struct timespec *)time);
	return 0;
}

int fxs_time_elapsed(void *hTimer, void *start, int *ms)
{
	struct timespec now, *s = start;

	(void)hTimer;
	clock_gettime(CLOCK_MONOTONIC, &now);
	*ms = s ? (int)((now.tv_sec - s->tv_sec) * 1000 + (now.tv_nsec - s->tv_nsec) / 1000000) : 0;
	return 0;
}
