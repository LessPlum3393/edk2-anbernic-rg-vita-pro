/*
 * btfirmware.h - the Realtek Bluetooth firmware patch loader
 *
 * The radio in the RG Vita Pro is a Realtek 8852B-family device.  The
 * firmware in the chip is the boot ROM code; the stack that runs the
 * Bluetooth protocol lives in a file that has to be sent to the chip after
 * reset.  This is the same procedure the Linux driver follows in
 * drivers/bluetooth/btrtl.c.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef BTFIRMWARE_H
#define BTFIRMWARE_H

#include <ntddk.h>

#include "bttransport.h"

//
// The name of the firmware file the driver reads from the directory it was
// installed in.  It is the file linux-firmware ships as
// rtl_bt/rtl8852bu_fw.bin.
//
#define BTFIRMWARE_FILE_NAME L"rtl8852bu_fw.bin"

//
// The vendor commands of the Realtek radio.
//
#define BTFW_OPCODE_READ_REG16    0xFC61
#define BTFW_OPCODE_ROM_VERSION   0xFC6D
#define BTFW_OPCODE_DOWNLOAD      0xFC20

//
// The size of one fragment of the download.
//
#define BTFW_FRAGMENT_LENGTH      252

//
// The command that reads the key id of the chip, the one the firmware file
// uses to pick the right security header.
//
#define BTFW_READ_PROJECT_ID      { 0x10, 0xA4, 0xAD, 0x00, 0xB0 }

//
// Send the firmware to the radio.  The file is the one linux-firmware ships
// as rtl_bt/rtl8852bu_fw.bin.
//
// Return Value:
//
//    STATUS_SUCCESS, or the reason the radio did not take the firmware.
//
NTSTATUS
BtFirmwareDownload(
    _In_ PBT_TRANSPORT                        Transport,
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_ ULONG                                FirmwareLength
    );

#endif /* BTFIRMWARE_H */
