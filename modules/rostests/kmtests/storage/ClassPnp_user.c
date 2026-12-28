/*
 * PROJECT:    RC95-OS kernel-mode tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    CLASSPNP storage-class dispatch regression tests
 * COPYRIGHT:  Copyright 1997-2028 RepOfCATV95
 */

/* kmt_test.h pulls in winioctl.h through the NDK. Select the complete
 * disk/storage definitions first; winioctl.h otherwise defines overlapping
 * types without the storage-property query declarations. */
#define WIN32_NO_STATUS
#define UNICODE
#include <windef.h>
#include <devioctl.h>
#include <ntdddisk.h>
#include <wchar.h>
#include <kmt_test.h>

#define CLASSPNP_QUERY_ITERATIONS 32
#define CLASSPNP_DEVICE_NAME_CHARS 64
#define CLASSPNP_DEVICE_LIST_CHARS 32768

static BOOL
IsDeviceNamePrefix(
    LPCWSTR DeviceName,
    LPCWSTR Prefix)
{
    SIZE_T PrefixLength = wcslen(Prefix);

    return (_wcsnicmp(DeviceName, Prefix, PrefixLength) == 0 &&
            DeviceName[PrefixLength] >= L'0' &&
            DeviceName[PrefixLength] <= L'9');
}

static BOOL
TestStorageDevice(
    LPCWSTR DevicePath,
    BOOL TestGeometry)
{
    HANDLE DeviceHandle;
    STORAGE_PROPERTY_QUERY Query;
    UCHAR DescriptorBuffer[512];
    PSTORAGE_DEVICE_DESCRIPTOR Descriptor;
    DISK_GEOMETRY_EX Geometry;
    DWORD BytesReturned;
    DWORD Iteration;
    BOOL Success;

    DeviceHandle = CreateFileW(DevicePath,
                               0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL,
                               OPEN_EXISTING,
                               0,
                               NULL);
    if (DeviceHandle == INVALID_HANDLE_VALUE)
    {
        trace("Skipping inaccessible storage device %S (error %lu)\n",
              DevicePath, GetLastError());
        return FALSE;
    }

    RtlZeroMemory(&Query, sizeof(Query));
    Query.PropertyId = StorageDeviceProperty;
    Query.QueryType = PropertyStandardQuery;

    RtlZeroMemory(DescriptorBuffer, sizeof(DescriptorBuffer));
    BytesReturned = 0;
    Success = DeviceIoControl(DeviceHandle,
                              IOCTL_STORAGE_QUERY_PROPERTY,
                              &Query,
                              sizeof(Query),
                              DescriptorBuffer,
                              sizeof(DescriptorBuffer),
                              &BytesReturned,
                              NULL);
    ok(Success != FALSE,
       "%S: IOCTL_STORAGE_QUERY_PROPERTY failed with error %lu\n",
       DevicePath, GetLastError());

    if (Success)
    {
        ok(BytesReturned >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties),
           "%S: descriptor response is too short: %lu bytes\n",
           DevicePath, BytesReturned);

        if (BytesReturned >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties))
        {
            Descriptor = (PSTORAGE_DEVICE_DESCRIPTOR)DescriptorBuffer;
            ok(Descriptor->Version >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties),
               "%S: invalid descriptor version %lu\n", DevicePath, Descriptor->Version);
            ok(Descriptor->Size >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties),
               "%S: invalid descriptor size %lu\n", DevicePath, Descriptor->Size);
        }

        for (Iteration = 0; Iteration < CLASSPNP_QUERY_ITERATIONS; ++Iteration)
        {
            RtlZeroMemory(DescriptorBuffer, sizeof(DescriptorBuffer));
            BytesReturned = 0;
            Success = DeviceIoControl(DeviceHandle,
                                      IOCTL_STORAGE_QUERY_PROPERTY,
                                      &Query,
                                      sizeof(Query),
                                      DescriptorBuffer,
                                      sizeof(DescriptorBuffer),
                                      &BytesReturned,
                                      NULL);
            ok(Success != FALSE,
               "%S: storage property query %lu failed with error %lu\n",
               DevicePath, Iteration, GetLastError());
            if (!Success)
                break;

            ok(BytesReturned >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties),
               "%S: storage property query %lu returned only %lu bytes\n",
               DevicePath, Iteration, BytesReturned);
        }
    }

    BytesReturned = 0;
    Success = DeviceIoControl(DeviceHandle,
                              IOCTL_STORAGE_QUERY_PROPERTY,
                              &Query,
                              sizeof(Query) - 1,
                              DescriptorBuffer,
                              sizeof(DescriptorBuffer),
                              &BytesReturned,
                              NULL);
    ok(Success == FALSE,
       "%S: storage property query accepted a truncated input structure\n",
       DevicePath);

    Query.PropertyId = (STORAGE_PROPERTY_ID)0x7fffffff;
    Query.QueryType = PropertyStandardQuery;
    BytesReturned = 0;
    Success = DeviceIoControl(DeviceHandle,
                              IOCTL_STORAGE_QUERY_PROPERTY,
                              &Query,
                              sizeof(Query),
                              DescriptorBuffer,
                              sizeof(DescriptorBuffer),
                              &BytesReturned,
                              NULL);
    ok(Success == FALSE,
       "%S: storage property query accepted an unknown property identifier\n",
       DevicePath);

    if (TestGeometry)
    {
        RtlZeroMemory(&Geometry, sizeof(Geometry));
        BytesReturned = 0;
        Success = DeviceIoControl(DeviceHandle,
                                  IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
                                  NULL,
                                  0,
                                  &Geometry,
                                  sizeof(Geometry),
                                  &BytesReturned,
                                  NULL);
        if (!Success &&
            (GetLastError() == ERROR_INVALID_FUNCTION ||
             GetLastError() == ERROR_NOT_SUPPORTED ||
             GetLastError() == ERROR_INVALID_PARAMETER))
        {
            trace("%S: drive geometry query is not supported\n", DevicePath);
        }
        else
        {
            ok(Success != FALSE,
               "%S: IOCTL_DISK_GET_DRIVE_GEOMETRY_EX failed with error %lu\n",
               DevicePath, GetLastError());
            if (Success)
            {
                ok(BytesReturned >= sizeof(DISK_GEOMETRY),
                   "%S: geometry response is too short: %lu bytes\n",
                   DevicePath, BytesReturned);
                ok(Geometry.Geometry.BytesPerSector != 0,
                   "%S: device reported zero bytes per sector\n", DevicePath);
            }
        }
    }

    CloseHandle(DeviceHandle);
    return TRUE;
}

START_TEST(ClassPnp)
{
    LPWSTR DeviceNames;
    WCHAR DevicePath[CLASSPNP_DEVICE_NAME_CHARS];
    LPWSTR DeviceName;
    DWORD NameListLength;
    DWORD OpenedDevices = 0;
    BOOL IsDisk;

    /*
     * Enumerate the DOS device namespace instead of assuming that
     * PhysicalDrive0 exists. This covers every named disk and CD-ROM device
     * that the test account can open, including systems whose first disk has
     * a nonzero unit number or which expose only optical storage.
     */
    DeviceNames = HeapAlloc(GetProcessHeap(), 0,
                            CLASSPNP_DEVICE_LIST_CHARS * sizeof(WCHAR));
    if (!DeviceNames)
    {
        skip(FALSE, "Unable to allocate storage device name list\n");
        return;
    }

    NameListLength = QueryDosDeviceW(NULL,
                                     DeviceNames,
                                     CLASSPNP_DEVICE_LIST_CHARS);
    if (NameListLength == 0)
    {
        skip(FALSE, "Could not enumerate storage device names (error %lu)\n",
             GetLastError());
        HeapFree(GetProcessHeap(), 0, DeviceNames);
        return;
    }

    for (DeviceName = DeviceNames;
         *DeviceName != L'\0';
         DeviceName += wcslen(DeviceName) + 1)
    {
        if (IsDeviceNamePrefix(DeviceName, L"PhysicalDrive"))
            IsDisk = TRUE;
        else if (IsDeviceNamePrefix(DeviceName, L"CdRom"))
            IsDisk = FALSE;
        else
            continue;

        if (wcslen(DeviceName) + ARRAYSIZE(L"\\\\.\\") > ARRAYSIZE(DevicePath))
        {
            ok(FALSE, "Storage device name is too long: %S\n", DeviceName);
            continue;
        }

        if (FAILED(StringCchPrintfW(DevicePath, ARRAYSIZE(DevicePath),
                                   L"\\\\.\\%ls", DeviceName)))
        {
            ok(FALSE, "Failed to format storage device path: %S\n", DeviceName);
            continue;
        }

        if (TestStorageDevice(DevicePath, IsDisk))
            ++OpenedDevices;
    }

    HeapFree(GetProcessHeap(), 0, DeviceNames);

    if (OpenedDevices == 0)
        skip(FALSE, "No accessible disk or CD-ROM devices were found\n");
    else
        trace("Exercised CLASSPNP queries on %lu storage device(s)\n",
              OpenedDevices);
}
