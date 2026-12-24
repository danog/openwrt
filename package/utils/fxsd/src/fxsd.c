// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * fxsd: brings up and runs the Zyxel EX5601-T0's phone port (FXS): an Si32282 ProSLIC on
 * SPI1 CS0 (spidev), reset on GPIO25, voice PCM on the MT7986 ETDM (ALSA card mt7986-slic).
 *
 * The chip is driven by the Silicon Labs ProSLIC API (proprietary, built privately, not in this
 * repo), through our spidev glue (spidev_ctrl.c). The init sequence and presets are exactly
 * those of Zyxel's ProSLIC_HWInit (sound/soc/codecs/si3218x/si3218x.c in Zyxel's GPL release,
 * built with -DSI3228X): reset, Init (patch + DC-DC), LB cal, DC feed 0, ring 0, PCM 2 (16-bit
 * linear, narrowband), impedance ZSYN_270_750_150_30_0, tone 0, PCM start, forward active,
 * then PCMTXLO/PCMRXLO = 1 (chan 0) / 17 (chan 1) and ENHANCE = 2 on both channels.
 *
 *   fxsd --check            start the PCM clock, read ID/ENHANCE/MSTRSTAT, print the plan;
 *                           no SLIC write, reset line untouched
 *   fxsd --init-only        init, print line measurements, idle with the line forward active
 *   fxsd                    init, then poll hook/interrupts every 20 ms and take commands
 *   options: --trace FILE (or FXSD_TRACE=FILE): log every SPI transaction (spidev_ctrl.c)
 *            --socket PATH (default /var/run/fxsd.sock), --no-platform-setup
 *
 * Commands (stdin, or one line per connection on the unix socket):
 *   ring on|off   tone dial|busy|ringback|off   linefeed open|fwd   status   quit
 * Events on stdout: "hook offhook", "hook onhook", "irq NAME", "alarm NAME".
 * On exit (quit, SIGTERM, SIGINT, error): linefeed open, PCM stop, SLIC held in reset.
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "proslic.h"
#include "si3228x.h"
#include "si3228x_registers.h"

#include "pcmclock.h"
#include "spidev_ctrl.h"

#define NUM_CHAN     2          /* Si3228x: dual channel; Zyxel inits both */
#define PORT         0          /* the board's one RJ11 jack */
#define POLL_MS      20

/* Presets in si3228x_LCCB_constants.c (Zyxel-tuned), as Zyxel's ProSLIC_HWInit uses them. */
#define PRESET_DCFEED     0     /* 50 V on-hook, 23 mA off-hook (Zyxel) */
#define PRESET_RING       0     /* 25 Hz, 52 Vrms, 3 REN (Zyxel) */
#define PRESET_PCM        2     /* PCM_16LIN: 16-bit linear, narrowband */
#define PRESET_ZSYNTH     1     /* ZSYN_270_750_150_30_0: 270 + (750 // 150 nF) */
#define PRESET_TONE_DIAL  0     /* TONEGEN_FCC_DIAL */
#define PRESET_TONE_BUSY  1     /* TONEGEN_FCC_BUSY */
#define PRESET_TONE_RBACK 2     /* TONEGEN_FCC_RINGBACK */

/* Register numbers used directly (si3228x_registers.h). */
#define R_ID       0
#define R_MSTRSTAT 3
#define R_PCMTXLO  12
#define R_PCMRXLO  14
#define R_LINEFEED 30
#define R_LCRRTP   34
#define R_ENHANCE  47

static const char *SPIDEV = "/dev/spidev1.0";
static const char *RESET_GPIO_DIR = "/sys/class/gpio/gpio537/direction"; /* GPIO25 = 512 + 25 */
static const char *PINMUX = "/sys/kernel/debug/pinctrl/1001f000.pinctrl-pinctrl_moore/pinmux-select";
static const char *PCM_PLAY = "hw:mt7986slic,0";
static const char *PCM_CAP = "hw:mt7986slic,1";

static volatile sig_atomic_t stop;
static struct fxs_ctrl ctrl;
static controlInterfaceType *hw;
static ProslicDeviceType *devices[NUM_CHAN];
static proslicChanType_ptr chans[NUM_CHAN];
static int inited, ringing, hook = -1;

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

/* PCM pins 62-65 to the "audio" function and the AFE interconnect on: not in OpenWrt's DT. */
static int platform_setup(void)
{
	static const char *switches[] = {"O124 I032_Switch", "O125 I033_Switch", "O018 I150_Switch", "O019 I151_Switch"};
	char cmd[160];
	FILE *f = fopen(PINMUX, "w");

	if (!f || fputs("pcm audio", f) < 0 || fclose(f) != 0) {
		fprintf(stderr, "fxsd: pinmux %s: %s\n", PINMUX, strerror(errno));
		return -1;
	}
	for (unsigned i = 0; i < sizeof(switches) / sizeof(*switches); i++) {
		snprintf(cmd, sizeof(cmd), "amixer -q -c mt7986slic cset name='%s' on", switches[i]);
		if (system(cmd) != 0) {
			fprintf(stderr, "fxsd: %s failed\n", cmd);
			return -1;
		}
	}
	return 0;
}

static const char *part_name(uint8_t id, uint8_t enhance)
{
	/* Si3228x_GetChipInfo: index = ((id & 0x38) >> 3) + 8 * (ENHANCE >> 7) */
	static const char *parts[16] = {
		"Si32283", "Si32282", "Si32287", "Si32286", "?", "?", "?", "?",
		"Si32281", "Si32280", "Si32285", "Si32284", "?", "?", "?", "?",
	};
	return parts[((id & 0x38) >> 3) + 8 * (enhance >> 7)];
}

static int check(void)
{
	for (int ch = 0; ch < NUM_CHAN; ch++) {
		uint8_t id = fxs_read_reg(&ctrl, ch, R_ID), en = fxs_read_reg(&ctrl, ch, R_ENHANCE);
		uint8_t ms = fxs_read_reg(&ctrl, ch, R_MSTRSTAT), lf = fxs_read_reg(&ctrl, ch, R_LINEFEED);

		printf("chan %d: ID 0x%02x ENHANCE 0x%02x -> %s rev %d; MSTRSTAT 0x%02x LINEFEED 0x%02x\n",
		       ch, id, en, id == 0xFF ? "no answer" : part_name(id, en), id & 7, ms, lf);
		if (id == 0xFF) {
			printf("no answer: is the SLIC out of reset (GPIO25 high) and the PCM clock running?\n");
			return 1;
		}
	}
	printf("plan (fxsd without --check):\n"
	       "  reset (250 ms low, 250 ms high); ProSLIC_Init on %d channels (patch, DC-DC, cal);\n"
	       "  LB cal; per channel: PCMTimeSlotSetup(0,0), DCFeed %d, Ring %d, PCM %d, Zsynth %d, Tone %d;\n"
	       "  PCMStart; linefeed FWD_ACTIVE; PCMTXLO/RXLO = 1 (chan 0), 17 (chan 1); ENHANCE = 2\n",
	       NUM_CHAN, PRESET_DCFEED, PRESET_RING, PRESET_PCM, PRESET_ZSYNTH, PRESET_TONE_DIAL);
	return 0;
}

static void shutdown_slic(void)
{
	if (hw) {
		for (int ch = 0; ch < NUM_CHAN; ch++) {
			if (chans[ch]) {
				ProSLIC_RingStop(chans[ch]);
				ProSLIC_ToneGenStop(chans[ch]);
				ProSLIC_SetLinefeedStatus(chans[ch], LF_OPEN);
				ProSLIC_PCMStop(chans[ch]);
			}
		}
	}
	fxs_reset(&ctrl, 1); /* hold the SLIC (and its DC-DC) in reset */
	printf("shutdown: linefeed open, PCM stopped, SLIC in reset\n");
	fflush(stdout);
}

static int init_slic(void)
{
	int32 lbcal = 0;
	int rc;

	/* Steps 1-4 of Zyxel's ProSLIC_HWInit: objects and our callbacks. */
	ProSLIC_createControlInterface(&hw);
	for (int i = 0; i < NUM_CHAN; i++)
		ProSLIC_createDevice(&devices[i]);
	for (int i = 0; i < NUM_CHAN; i++) {
		ProSLIC_createChannel(&chans[i]);
		ProSLIC_SWInitChan(chans[i], i, SI3228X_TYPE, devices[0], hw);
		ProSLIC_setSWDebugMode(chans[i], TRUE);
	}
	ProSLIC_setControlInterfaceCtrlObj(hw, &ctrl);
	ProSLIC_setControlInterfaceReset(hw, fxs_reset);
	ProSLIC_setControlInterfaceWriteRegister(hw, fxs_write_reg);
	ProSLIC_setControlInterfaceReadRegister(hw, fxs_read_reg);
	ProSLIC_setControlInterfaceWriteRAM(hw, fxs_write_ram);
	ProSLIC_setControlInterfaceReadRAM(hw, fxs_read_ram);
	ProSLIC_setControlInterfaceTimerObj(hw, &ctrl);
	ProSLIC_setControlInterfaceDelay(hw, fxs_delay);
	ProSLIC_setControlInterfaceTimeElapsed(hw, fxs_time_elapsed);
	ProSLIC_setControlInterfaceGetTime(hw, fxs_get_time);
	ProSLIC_setControlInterfaceSemaphore(hw, NULL);

	/* Step 5: reset (VDD, PCLK and FSYNC must be present: the PCM clock already runs). */
	ProSLIC_Reset(chans[0]);

	/* Step 6: patch load, DC-DC power-up, calibrations. */
	rc = ProSLIC_Init(chans, NUM_CHAN);
	for (int i = 0; i < NUM_CHAN; i++) {
		if (chans[i]->error != 0) {
			fprintf(stderr, "fxsd: ProSLIC_Init chan %d: error %d (rc %d)\n", i, chans[i]->error, rc);
			return -1;
		}
	}
	if (stop)
		return -1;

	/* Step 7: longitudinal balance calibration. */
	ProSLIC_LBCal(chans, NUM_CHAN);
	for (int i = 0; i < NUM_CHAN; i++) {
		ProSLIC_GetLBCalResultPacked(chans[i], &lbcal);
		printf("chan %d: LBCal 0x%08X\n", i, (unsigned)lbcal);
	}

	/* Step 8: Zyxel's presets. */
	for (int i = 0; i < NUM_CHAN; i++) {
		ProSLIC_PCMTimeSlotSetup(chans[i], 0, 0);
		ProSLIC_DCFeedSetup(chans[i], PRESET_DCFEED);
		ProSLIC_RingSetup(chans[i], PRESET_RING);
		ProSLIC_PCMSetup(chans[i], PRESET_PCM);
		ProSLIC_ZsynthSetup(chans[i], PRESET_ZSYNTH);
		ProSLIC_ToneGenSetup(chans[i], PRESET_TONE_DIAL);
	}
	for (int i = 0; i < NUM_CHAN; i++)
		ProSLIC_PCMStart(chans[i]);
	for (int i = 0; i < NUM_CHAN; i++)
		ProSLIC_SetLinefeedStatus(chans[i], LF_FWD_ACTIVE);

	/* Step 9: time slots (TX/RX start 1 for chan 0, 17 for chan 1) and ENHANCE = 2 (8 kHz). */
	ProSLIC_WriteReg(chans[0], R_PCMTXLO, 1);
	ProSLIC_WriteReg(chans[0], R_PCMRXLO, 1);
	ProSLIC_WriteReg(chans[1], R_PCMTXLO, 17);
	ProSLIC_WriteReg(chans[1], R_PCMRXLO, 17);
	ProSLIC_WriteReg(chans[0], R_ENHANCE, 2);
	ProSLIC_WriteReg(chans[1], R_ENHANCE, 2);
	inited = 1;
	return 0;
}

static void measurements(FILE *out, int ch)
{
	static const struct {
		const char *name;
		uInt16 addr;
	} m[] = {
		{"VBAT", MADC_VBAT}, {"VTIP", MADC_VTIPC}, {"VRING", MADC_VRINGC}, {"VLONG", MADC_VLONG},
		{"ILOOP", MADC_ILOOP}, {"ILONG", MADC_ILONG},
	};

	fprintf(out, "chan %d MADC (API default scaling: voltages in mV, currents in uA):", ch);
	for (unsigned i = 0; i < sizeof(m) / sizeof(*m); i++)
		fprintf(out, " %s=%ld", m[i].name, (long)ProSLIC_ReadMADCScaled(chans[ch], m[i].addr, 0));
	fprintf(out, "\n");
}

static void status(FILE *out)
{
	uInt8 h = 0;

	ProSLIC_ReadHookStatus(chans[PORT], &h);
	fprintf(out, "port %d: %s, LINEFEED 0x%02x, LCRRTP 0x%02x, MSTRSTAT 0x%02x, ringing %d, pcm clock %s\n",
		PORT, h == PROSLIC_OFFHOOK ? "offhook" : "onhook", ProSLIC_ReadReg(chans[PORT], R_LINEFEED),
		ProSLIC_ReadReg(chans[PORT], R_LCRRTP), ProSLIC_ReadReg(chans[PORT], R_MSTRSTAT), ringing,
		pcmclock_running() ? "running" : "STOPPED");
	measurements(out, PORT);
}

static const char *irq_name(ProslicInt irq)
{
	switch (irq) {
	case IRQ_RING_TRIP: return "RING_TRIP";
	case IRQ_LOOP_STATUS: return "LOOP_STATUS";
	case IRQ_VBAT: return "VBAT";
	case IRQ_RING_T1: return "RING_T1";
	case IRQ_RING_T2: return "RING_T2";
	case IRQ_OSC1_T1: return "OSC1_T1";
	case IRQ_OSC1_T2: return "OSC1_T2";
	case IRQ_OSC2_T1: return "OSC2_T1";
	case IRQ_OSC2_T2: return "OSC2_T2";
	case IRQ_LONG_STAT: return "LONG_STAT";
	case IRQ_PQ1: return "PQ1";
	case IRQ_PQ2: return "PQ2";
	case IRQ_PQ3: return "PQ3";
	case IRQ_PQ4: return "PQ4";
	case IRQ_PQ5: return "PQ5";
	case IRQ_PQ6: return "PQ6";
	case IRQ_P_THERM: return "P_THERM";
	case IRQ_P_OFFLD: return "P_OFFLD";
	case IRQ_RING_FAIL: return "RING_FAIL";
	default: return NULL;
	}
}

static int is_power_alarm(ProslicInt irq)
{
	return (irq >= IRQ_PQ1 && irq <= IRQ_PQ6) || irq == IRQ_P_THERM || irq == IRQ_P_OFFLD;
}

/* One poll: hook state change, pending interrupts. Power/thermal alarms open the line. */
static void poll_slic(void)
{
	ProslicInt irqs[MAX_PROSLIC_IRQS];
	proslicIntType pending = {irqs, 0};
	uInt8 h = 0;

	ProSLIC_ReadHookStatus(chans[PORT], &h);
	if ((int)h != hook) {
		hook = h;
		printf("hook %s\n", h == PROSLIC_OFFHOOK ? "offhook" : "onhook");
		if (h == PROSLIC_OFFHOOK && ringing) {
			ProSLIC_RingStop(chans[PORT]);
			ringing = 0;
		}
	}
	for (int ch = 0; ch < NUM_CHAN; ch++) {
		if (ProSLIC_GetInterrupts(chans[ch], &pending) <= 0)
			continue;
		for (int i = 0; i < pending.number; i++) {
			const char *n = irq_name(irqs[i]);

			if (is_power_alarm(irqs[i])) {
				printf("alarm %s chan %d: line opened\n", n ? n : "?", ch);
				ProSLIC_SetLinefeedStatus(chans[ch], LF_OPEN);
				if (ch == PORT)
					ringing = 0;
			} else if (n) {
				printf("irq %s chan %d\n", n, ch);
			}
		}
	}
	fflush(stdout);
}

static void command(char *line, FILE *out)
{
	char *a = strtok(line, " \t\r\n"), *b = strtok(NULL, " \t\r\n");

	if (!a)
		return;
	if (!strcmp(a, "ring") && b && !strcmp(b, "on")) {
		ringing = ProSLIC_RingStart(chans[PORT]) == RC_NONE;
		fprintf(out, ringing ? "ok\n" : "error\n");
	} else if (!strcmp(a, "ring") && b && !strcmp(b, "off")) {
		ProSLIC_RingStop(chans[PORT]);
		ringing = 0;
		fprintf(out, "ok\n");
	} else if (!strcmp(a, "tone") && b) {
		int preset = !strcmp(b, "dial") ? PRESET_TONE_DIAL : !strcmp(b, "busy") ? PRESET_TONE_BUSY :
			     !strcmp(b, "ringback") ? PRESET_TONE_RBACK : -1;

		ProSLIC_ToneGenStop(chans[PORT]);
		if (preset >= 0) {
			ProSLIC_ToneGenSetup(chans[PORT], preset);
			/* dial tone is continuous; busy and ringback use the preset's cadence timers */
			ProSLIC_ToneGenStart(chans[PORT], preset != PRESET_TONE_DIAL);
		}
		fprintf(out, preset >= 0 || !strcmp(b, "off") ? "ok\n" : "unknown tone\n");
	} else if (!strcmp(a, "linefeed") && b && (!strcmp(b, "open") || !strcmp(b, "fwd"))) {
		ProSLIC_SetLinefeedStatus(chans[PORT], !strcmp(b, "open") ? LF_OPEN : LF_FWD_ACTIVE);
		fprintf(out, "ok\n");
	} else if (!strcmp(a, "status")) {
		status(out);
	} else if (!strcmp(a, "quit")) {
		stop = 1;
		fprintf(out, "ok\n");
	} else {
		fprintf(out, "commands: ring on|off, tone dial|busy|ringback|off, linefeed open|fwd, status, quit\n");
	}
	fflush(out);
}

static int listen_socket(const char *path)
{
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (fd < 0 || strlen(path) >= sizeof(sa.sun_path))
		return -1;
	strcpy(sa.sun_path, path);
	unlink(path);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || chmod(path, 0600) < 0 || listen(fd, 4) < 0) {
		fprintf(stderr, "fxsd: socket %s: %s\n", path, strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

static void serve_client(int lfd)
{
	char buf[256];
	int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
	ssize_t n;
	FILE *f;

	if (c < 0)
		return;
	n = read(c, buf, sizeof(buf) - 1);
	if (n > 0) {
		buf[n] = '\0';
		f = fdopen(c, "w");
		if (f) {
			command(buf, f);
			fclose(f);
			return;
		}
	}
	close(c);
}

static void usage(void)
{
	fprintf(stderr, "usage: fxsd [--check | --init-only] [--trace FILE] [--socket PATH] [--no-platform-setup]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{"check", no_argument, NULL, 'c'}, {"dry-run", no_argument, NULL, 'c'},
		{"init-only", no_argument, NULL, 'i'}, {"trace", required_argument, NULL, 't'},
		{"socket", required_argument, NULL, 's'}, {"no-platform-setup", no_argument, NULL, 'n'},
		{NULL, 0, NULL, 0},
	};
	const char *trace = getenv("FXSD_TRACE"), *sock = "/var/run/fxsd.sock";
	int do_check = 0, init_only = 0, platform = 1, o, rc = 0, lfd = -1, stdin_open = 1;
	struct sigaction sa = {.sa_handler = on_signal};

	while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
		switch (o) {
		case 'c': do_check = 1; break;
		case 'i': init_only = 1; break;
		case 't': trace = optarg; break;
		case 's': sock = optarg; break;
		case 'n': platform = 0; break;
		default: usage();
		}
	}
	if (do_check && init_only)
		usage();
	setvbuf(stdout, NULL, _IOLBF, 0);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (fxs_ctrl_open(&ctrl, SPIDEV, RESET_GPIO_DIR, do_check) < 0)
		return 1;
	fxs_trace_open(&ctrl, trace);
	if (platform && platform_setup() < 0)
		return 1;
	/* The ProSLIC needs PCLK/FSYNC before reset is released and for as long as it runs. */
	if (pcmclock_start(PCM_PLAY, PCM_CAP) < 0)
		return 1;
	usleep(100000);

	if (do_check) {
		rc = check();
		pcmclock_stop();
		return rc;
	}

	if (init_slic() < 0) {
		fprintf(stderr, "fxsd: init failed: opening the line and holding the SLIC in reset\n");
		shutdown_slic();
		pcmclock_stop();
		return 1;
	}
	printf("init done: port %d forward active\n", PORT);
	for (int ch = 0; ch < NUM_CHAN; ch++)
		measurements(stdout, ch);

	if (!init_only)
		lfd = listen_socket(sock);
	while (!stop) {
		struct pollfd p[2] = {{.fd = init_only || !stdin_open ? -1 : STDIN_FILENO, .events = POLLIN},
				      {.fd = lfd, .events = POLLIN}};

		if (poll(p, 2, POLL_MS) > 0) {
			if (p[0].revents & (POLLIN | POLLHUP)) {
				char line[256];

				if (fgets(line, sizeof(line), stdin))
					command(line, stdout);
				else
					stdin_open = 0;
			}
			if (p[1].revents & POLLIN)
				serve_client(lfd);
		}
		if (!init_only)
			poll_slic();
		if (!pcmclock_running()) {
			fprintf(stderr, "fxsd: PCM clock stopped: shutting the line down\n");
			rc = 1;
			break;
		}
	}
	if (lfd >= 0) {
		close(lfd);
		unlink(sock);
	}
	shutdown_slic();
	pcmclock_stop();
	return rc;
}
