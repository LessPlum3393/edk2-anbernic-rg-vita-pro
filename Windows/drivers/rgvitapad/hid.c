/*
 * hid.c - Composite HID descriptor presented by rgvitapad (vhf.sys):
 *
 *   Report ID 1: Generic Desktop / Game Pad (fallback when EnableXInput=0)
 *                - X, Y, Rx, Ry (16-bit signed -32767..32767)
 *                - Z, Rz triggers (8-bit unsigned 0..255)
 *                - 19 buttons + 5 pad bits
 *   Report ID 2: Consumer Control (Volume Up / Down + 6 pad bits)
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "rgvitapad.h"

UCHAR RgPadReportDescriptor[] = {
    /* Report ID 1: Game Pad (4x16-bit axes + 2x8-bit triggers + 19 buttons + 5 pad bits = 13 bytes) */
    0x05, 0x01,                         /* USAGE_PAGE (Generic Desktop)      */
    0x09, 0x05,                         /* USAGE (Game Pad)                  */
    0xA1, 0x01,                         /* COLLECTION (Application)          */
    0x85, RGPAD_REPORT_ID_GAMEPAD,      /*   REPORT_ID (1)                   */

    /* Analog sticks: X, Y, Rx, Ry (-32767..32767) */
    0x09, 0x30,                         /*   USAGE (X)                       */
    0x09, 0x31,                         /*   USAGE (Y)                       */
    0x09, 0x33,                         /*   USAGE (Rx)                      */
    0x09, 0x34,                         /*   USAGE (Ry)                      */
    0x16, 0x01, 0x80,                   /*   LOGICAL_MINIMUM (-32767)        */
    0x26, 0xFF, 0x7F,                   /*   LOGICAL_MAXIMUM (32767)         */
    0x75, 0x10,                         /*   REPORT_SIZE (16)                */
    0x95, 0x04,                         /*   REPORT_COUNT (4)                */
    0x81, 0x02,                         /*   INPUT (Data,Var,Abs)            */

    /* Analog triggers: Z, Rz (0..255) */
    0x09, 0x32,                         /*   USAGE (Z)                       */
    0x09, 0x35,                         /*   USAGE (Rz)                      */
    0x15, 0x00,                         /*   LOGICAL_MINIMUM (0)             */
    0x26, 0xFF, 0x00,                   /*   LOGICAL_MAXIMUM (255)           */
    0x75, 0x08,                         /*   REPORT_SIZE (8)                 */
    0x95, 0x02,                         /*   REPORT_COUNT (2)                */
    0x81, 0x02,                         /*   INPUT (Data,Var,Abs)            */

    /* 19 buttons + 5 constant padding bits */
    0x05, 0x09,                         /*   USAGE_PAGE (Button)             */
    0x19, 0x01,                         /*   USAGE_MINIMUM (Button 1)        */
    0x29, 0x13,                         /*   USAGE_MAXIMUM (Button 19)       */
    0x15, 0x00,                         /*   LOGICAL_MINIMUM (0)             */
    0x25, 0x01,                         /*   LOGICAL_MAXIMUM (1)             */
    0x75, 0x01,                         /*   REPORT_SIZE (1)                 */
    0x95, 0x13,                         /*   REPORT_COUNT (19)               */
    0x81, 0x02,                         /*   INPUT (Data,Var,Abs)            */
    0x95, 0x05,                         /*   REPORT_COUNT (5)                */
    0x81, 0x03,                         /*   INPUT (Cnst,Var,Abs)            */
    0xC0,                               /* END_COLLECTION                    */

    /* Report ID 2: Consumer Control (Vol+, Vol- + 6 pad bits = 1 byte) */
    0x05, 0x0C,                         /* USAGE_PAGE (Consumer)             */
    0x09, 0x01,                         /* USAGE (Consumer Control)          */
    0xA1, 0x01,                         /* COLLECTION (Application)          */
    0x85, RGPAD_REPORT_ID_CONSUMER,     /*   REPORT_ID (2)                   */
    0x09, 0xE9,                         /*   USAGE (Volume Increment)        */
    0x09, 0xEA,                         /*   USAGE (Volume Decrement)        */
    0x15, 0x00,                         /*   LOGICAL_MINIMUM (0)             */
    0x25, 0x01,                         /*   LOGICAL_MAXIMUM (1)             */
    0x75, 0x01,                         /*   REPORT_SIZE (1)                 */
    0x95, 0x02,                         /*   REPORT_COUNT (2)                */
    0x81, 0x02,                         /*   INPUT (Data,Var,Abs)            */
    0x95, 0x06,                         /*   REPORT_COUNT (6)                */
    0x81, 0x03,                         /*   INPUT (Cnst,Var,Abs)            */
    0xC0                                /* END_COLLECTION                    */
};

USHORT RgPadReportDescriptorLength = sizeof(RgPadReportDescriptor);
