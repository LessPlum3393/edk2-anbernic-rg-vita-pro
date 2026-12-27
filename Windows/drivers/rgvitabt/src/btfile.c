/*
 * btfile.c - reading a file from the directory the driver was installed in
 *
 * The framework does not hand out the driver object, but the device object
 * it owns does point at it, and the driver object knows where the driver was
 * installed.  The file is then opened relative to that directory, so the
 * path does not have to be built by hand.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "btfile.h"

#define BTFILE_POOL_TAG 'pFbT'

NTSTATUS
BtFileReadFromDriverDirectory(
    _In_  WDFDEVICE Device,
    _In_  PCWSTR   Name,
    _Out_ PUCHAR   *Data,
    _Out_ PULONG   Length
    )
/*++
Routine Description:

    Read a file that sits next to the driver.

Return Value:

    STATUS_SUCCESS, or the reason the file could not be read.

--*/
{
    NTSTATUS                  Status;
    PDEVICE_OBJECT            DeviceObject;
    HANDLE                    Directory = NULL;
    HANDLE                    File = NULL;
    UNICODE_STRING            Path;
    OBJECT_ATTRIBUTES         Attributes;
    IO_STATUS_BLOCK           IoStatus;
    FILE_STANDARD_INFORMATION Information;
    PUCHAR                    Buffer = NULL;
    ULONG                     Size = 0;
    ULONG                     Read = 0;
    LARGE_INTEGER             Offset;

    PAGED_CODE();

    *Data = NULL;
    *Length = 0;

    DeviceObject = WdfDeviceWdmGetDeviceObject(Device);
    if (DeviceObject == NULL) {
        return STATUS_DEVICE_REMOVED;
    }

    Status = IoGetDriverDirectory(DeviceObject->DriverObject, DriverDirectoryImage, 0, &Directory);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    RtlInitUnicodeString(&Path, Name);

    InitializeObjectAttributes(&Attributes, &Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, Directory, NULL);

    Status = ZwCreateFile(&File,
                           GENERIC_READ | SYNCHRONIZE,
                           &Attributes,
                           &IoStatus,
                           NULL,
                           FILE_ATTRIBUTE_NORMAL,
                           FILE_SHARE_READ,
                           FILE_OPEN,
                           FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                           NULL,
                           0);
    if (!NT_SUCCESS(Status)) {
        ZwClose(Directory);
        return Status;
    }

    Status = ZwQueryInformationFile(File, &IoStatus, &Information,
                                    sizeof(Information), FileStandardInformation);
    if (!NT_SUCCESS(Status)) {
        ZwClose(File);
        ZwClose(Directory);
        return Status;
    }

    Size = (ULONG) Information.EndOfFile.QuadPart;
    if (Size == 0) {
        ZwClose(File);
        ZwClose(Directory);
        return STATUS_INVALID_PARAMETER;
    }

    Buffer = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, BTFILE_POOL_TAG);
    if (Buffer == NULL) {
        ZwClose(File);
        ZwClose(Directory);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Offset.QuadPart = 0;
    Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Buffer, Size, &Offset, NULL);
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Buffer, BTFILE_POOL_TAG);
        ZwClose(File);
        ZwClose(Directory);
        return Status;
    }
    Read = (ULONG) IoStatus.Information;

    ZwClose(File);
    ZwClose(Directory);

    *Data = Buffer;
    *Length = Read;

    return STATUS_SUCCESS;
}
