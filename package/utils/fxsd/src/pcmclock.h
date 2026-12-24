/* SPDX-License-Identifier: GPL-2.0-or-later */
/* fxsd: keeps the MT7986 ETDM PCM bus (PCLK/FSYNC) running, which the ProSLIC needs. */
#ifndef FXSD_PCMCLOCK_H
#define FXSD_PCMCLOCK_H

int pcmclock_start(const char *playback_dev, const char *capture_dev);
int pcmclock_running(void);
void pcmclock_stop(void);

#endif
