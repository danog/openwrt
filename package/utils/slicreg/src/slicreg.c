// slicreg: read/write the EX5601-T0's ProSLIC (Si3228x) registers through spidev.
//
// Framing (as MediaTek's GPL glue uses it with 8-bit words and 4-byte transfers):
//   read:  one CS cycle: write [0x60 | chan, reg], then read 2 bytes; the value is the first.
//   write: one CS cycle: [0x20 | chan, reg, value, value].
// chan: channel 0 -> 0x00, channel 1 -> 0x10. SPI mode 3, 4 MHz.
//
//   slicreg [-d /dev/spidev1.0] r CH REG
//   slicreg [-d dev] w CH REG VALUE
//   slicreg [-d dev] dump CH FROM TO
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const uint8_t chan_addr[2] = {0x00, 0x10};

static int spi_open(const char *dev)
{
	int fd = open(dev, O_RDWR);
	uint8_t mode = SPI_MODE_3, bits = 8;
	uint32_t speed = 4000000;

	if (fd < 0) {
		perror(dev);
		exit(1);
	}
	if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 || ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
	    ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
		perror("spi setup");
		exit(1);
	}
	return fd;
}

static int reg_read(int fd, int ch, uint8_t reg)
{
	uint8_t tx[2] = {0x60 | chan_addr[ch], reg}, rx[2] = {0xff, 0xff};
	struct spi_ioc_transfer t[2];

	memset(t, 0, sizeof(t));
	t[0].tx_buf = (unsigned long)tx;
	t[0].len = 2;
	t[1].rx_buf = (unsigned long)rx;
	t[1].len = 2;
	if (ioctl(fd, SPI_IOC_MESSAGE(2), t) < 0) {
		perror("read");
		exit(1);
	}
	return rx[0];
}

static void reg_write(int fd, int ch, uint8_t reg, uint8_t val)
{
	uint8_t tx[4] = {0x20 | chan_addr[ch], reg, val, val};
	struct spi_ioc_transfer t;

	memset(&t, 0, sizeof(t));
	t.tx_buf = (unsigned long)tx;
	t.len = 4;
	if (ioctl(fd, SPI_IOC_MESSAGE(1), &t) < 0) {
		perror("write");
		exit(1);
	}
}

static long num(const char *s, long max)
{
	char *end;
	long v = strtol(s, &end, 0);

	if (*s == '\0' || *end != '\0' || v < 0 || v > max) {
		fprintf(stderr, "bad number: %s\n", s);
		exit(2);
	}
	return v;
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/spidev1.0";
	int i = 1, fd, ch;

	if (argc > 2 && strcmp(argv[1], "-d") == 0) {
		dev = argv[2];
		i = 3;
	}
	if (argc - i < 3) {
		fprintf(stderr, "usage: slicreg [-d dev] r CH REG | w CH REG VALUE | dump CH FROM TO\n");
		return 2;
	}
	fd = spi_open(dev);
	ch = num(argv[i + 1], 1);
	if (strcmp(argv[i], "r") == 0) {
		printf("0x%02x\n", reg_read(fd, ch, num(argv[i + 2], 255)));
	} else if (strcmp(argv[i], "w") == 0 && argc - i >= 4) {
		reg_write(fd, ch, num(argv[i + 2], 255), num(argv[i + 3], 255));
	} else if (strcmp(argv[i], "dump") == 0 && argc - i >= 4) {
		long from = num(argv[i + 2], 255), to = num(argv[i + 3], 255);

		for (long r = from; r <= to; r++)
			printf("%3ld 0x%02x\n", r, reg_read(fd, ch, r));
	} else {
		fprintf(stderr, "unknown command\n");
		return 2;
	}
	return 0;
}
