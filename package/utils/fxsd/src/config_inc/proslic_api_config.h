/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ProSLIC API build configuration for fxsd (userspace). Our own file, with the same switches as
 * the kernel build in Zyxel's GPL release (every optional feature compiled in, debug messages
 * on, no traces, no file logging, default patch names), printing to stderr instead of printk.
 */
#ifndef PROSLIC_API_CFG
#define PROSLIC_API_CFG

#include <stdio.h>

#define ENABLE_DEBUG
#define PROSLIC_OPTIMIZE_INTERRUPTS
#define PRINT_TO_STRING 0

#define SI3217X_PATCH_B_DEFAULT    RevBPatch
#define SI3217X_PATCH_C_DEFAULT    RevCPatch
#define SI3218X_PATCH_A_DEFAULT    RevAPatch
#define SI3219X_PATCH_A_DEFAULT    RevAPatch
#define SI3226X_PATCH_C_DEFAULT    RevCPatch
#define SI3228X_PATCH_A_DEFAULT    RevAPatch

#define LOGPRINT(...) fprintf(stderr, __VA_ARGS__)

#ifdef ENABLE_DEBUG
#define DEBUG_ENABLED(X) ((X)->debugMode & 1)
#define DEBUG_PRINT(CHPTR, ...) if (DEBUG_ENABLED(CHPTR)) LOGPRINT(__VA_ARGS__)
#endif

#define PSTN_DET_OPEN_FEMF_SETTLE 1500
#define PSTN_DET_DIFF_SAMPLES     4
#define PSTN_DET_MIN_ILOOP        700
#define PSTN_DET_MAX_FEMF         10000
#define PSTN_DET_POLL_RATE        10
#define PSTN_DET_DIFF_IV1_SETTLE  1000
#define PSTN_DET_DIFF_IV2_SETTLE  1000

#define SIVOICE_CFG_NEWTYPES_ONLY 1

#endif
