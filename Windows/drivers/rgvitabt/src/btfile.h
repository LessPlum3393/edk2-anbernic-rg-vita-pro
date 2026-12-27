/*
 * btfile.h - reading a file from the directory the driver was installed in
 *
 * The firmware the radio needs is installed next to the driver, where the
 * driver reads it, the same way the Wi-Fi driver reads its own firmware.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef BTFILE_H
#define BTFILE_H

#include <ntddk.h>
#include <wdf.h>

//
// Read a file from the directory the driver was installed in.  The caller
// owns the buffer and gives it back with ExFreePool.
//
NTSTATUS
BtFileReadFromDriverDirectory(
    _In_  WDFDEVICE Device,
    _In_  PCWSTR   Name,
    _Out_ PUCHAR   *Data,
    _Out_ PULONG   Length
    );

#endif /* BTFILE_H */
