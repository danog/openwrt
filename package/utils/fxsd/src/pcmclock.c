// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * fxsd: keep the MT7986 ETDM PCM bus running for as long as fxsd lives. The ProSLIC's PLL locks
 * to PCLK (and FSYNC): without them the chip doesn't even answer on SPI, and the mainline ETDM
 * driver stops both clocks whenever either direction stops. So both directions stay open: a
 * thread writes silence to the playback device and reads (and drops) the capture device,
 * 8 kHz S16_LE mono (BCLK = 8000 * 2 slots * 16 = 256 kHz), recovering from xruns.
 * Later the voice path will share these devices (dmix/dsnoop) or take over this loop.
 */
#include "pcmclock.h"

#include <alsa/asoundlib.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define RATE    8000
#define PERIOD  160 /* 20 ms */

static snd_pcm_t *play, *cap;
static pthread_t thread;
static atomic_int run, alive;

static int open_pcm(snd_pcm_t **pcm, const char *dev, snd_pcm_stream_t dir)
{
	int rc = snd_pcm_open(pcm, dev, dir, 0);

	if (rc < 0) {
		fprintf(stderr, "fxsd: pcm %s: %s\n", dev, snd_strerror(rc));
		return rc;
	}
	rc = snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, RATE, 0, 100000);
	if (rc < 0) {
		fprintf(stderr, "fxsd: pcm %s params: %s\n", dev, snd_strerror(rc));
		snd_pcm_close(*pcm);
		*pcm = NULL;
	}
	return rc;
}

static void *loop(void *arg)
{
	int16_t silence[PERIOD], scratch[PERIOD];

	(void)arg;
	memset(silence, 0, sizeof(silence));
	/* Prime playback with 2 periods so it never starts empty. */
	snd_pcm_writei(play, silence, PERIOD);
	snd_pcm_writei(play, silence, PERIOD);
	snd_pcm_start(cap);
	alive = 1;
	while (run) {
		snd_pcm_sframes_t n = snd_pcm_writei(play, silence, PERIOD);

		if (n < 0 && snd_pcm_recover(play, (int)n, 1) < 0)
			fprintf(stderr, "fxsd: playback: %s\n", snd_strerror((int)n));
		n = snd_pcm_readi(cap, scratch, PERIOD);
		if (n < 0 && snd_pcm_recover(cap, (int)n, 1) < 0)
			fprintf(stderr, "fxsd: capture: %s\n", snd_strerror((int)n));
	}
	alive = 0;
	return NULL;
}

int pcmclock_start(const char *playback_dev, const char *capture_dev)
{
	if (open_pcm(&play, playback_dev, SND_PCM_STREAM_PLAYBACK) < 0)
		return -1;
	if (open_pcm(&cap, capture_dev, SND_PCM_STREAM_CAPTURE) < 0) {
		snd_pcm_close(play);
		play = NULL;
		return -1;
	}
	run = 1;
	if (pthread_create(&thread, NULL, loop, NULL) != 0) {
		run = 0;
		snd_pcm_close(cap);
		snd_pcm_close(play);
		cap = play = NULL;
		return -1;
	}
	return 0;
}

int pcmclock_running(void)
{
	return alive;
}

void pcmclock_stop(void)
{
	if (!play)
		return;
	run = 0;
	pthread_join(thread, NULL);
	snd_pcm_drop(play);
	snd_pcm_drop(cap);
	snd_pcm_close(play);
	snd_pcm_close(cap);
	play = cap = NULL;
}
