/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Userspace replacement for the ProSLIC API's config_inc/si_voice_datatypes.h (the copy in
 * Zyxel's GPL release targets the Linux kernel). Our own file: the API itself is not in this
 * repo (see ../README.md).
 */
#ifndef DATATYPES_H
#define DATATYPES_H

#include "proslic_api_config.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef TRUE
#define TRUE (1)
#endif
#ifndef FALSE
#define FALSE (0)
#endif

typedef uint8_t  BOOLEAN;
typedef int8_t   int8;
typedef uint8_t  uInt8;
typedef uInt8    uChar;
typedef int16_t  int16;
typedef uint16_t uInt16;
typedef int32_t  int32;
typedef uint32_t uInt32;
typedef uint32_t ramData;

#define SIVOICE_CALLOC(X, Y) calloc((X), (Y))
#define SIVOICE_FREE(X)      free((X))
#define SIVOICE_MALLOC(X)    malloc((X))
#define SIVOICE_STRCPY       strcpy
#define SIVOICE_STRNCPY      strncpy
#define SIVOICE_MEMSET       memset
#define SIVOICE_ABS          abs

#endif
