/* What ATIM6MP.SYS and ATIM6XP.DLL, the two parts of the driver for Windows
 * XP, agree on, besides M6INFO in m6info.h.
 * SPDX-License-Identifier: MIT */
#ifndef ATIM6XP_H
#define ATIM6XP_H

/* The miniport's answer: M6INFO *, in memory that both may use at any time.
 * Its fb_lin is 0: the display driver maps the video memory itself, with
 * IOCTL_VIDEO_MAP_VIDEO_MEMORY. */
#define IOCTL_VIDEO_ATIM6_INFO  CTL_CODE(FILE_DEVICE_VIDEO, 0x8A6, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* behind the M6INFO.vram bytes: 64 x 64 pixels of four bytes */
#define POINTER_BYTES   0x4000

#endif
