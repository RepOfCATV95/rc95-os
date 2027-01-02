/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Detached BCD store and typed object regression tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include "rc95bcd.h"
#include <stdio.h>
#include <string.h>

static uint8_t Image[RC95BCD_EMPTY_STORE_SIZE];
static uint8_t Original[RC95BCD_EMPTY_STORE_SIZE];
static uint8_t Scratch[2u * RC95BCD_EMPTY_STORE_SIZE];
static const char Manager[] = "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
static const char Loader[] = "{12345678-1234-4567-89ab-0123456789ab}";
static const char Device[] = "{12345678-1234-4567-89ab-0123456789ac}";
static const uint8_t Title[] = {'R',0,'C',0,'9',0,'5',0,0,0};

typedef struct _VISITS
{
    uint32_t Count;
    uint32_t Types[3];
} VISITS;

static RC95LDR_STATUS
Visit(const RC95BCD_OBJECT_INFO *Info, void *Context)
{
    VISITS *Visits = (VISITS *)Context;
    if (Visits->Count >= 3u)
        return Rc95LdrCorruptData;
    Visits->Types[Visits->Count++] = Info->Type;
    return Rc95LdrSuccess;
}

#define CHECK(Condition) do { if (!(Condition)) { \
    fprintf(stderr, "BCD store test failed at line %d\n", __LINE__); return 1; \
} } while (0)

int main(void)
{
    RC95BCD_HIVE Hive;
    RC95BCD_VALUE Value;
    uint32_t ManagerCell, LoaderCell, DeviceCell;
    uint8_t LoaderGuid[16], DeviceGuid[16], Order[20] = {1,0,0,0};
    VISITS Visits = {0, {0,0,0}};

    memset(Image, 0xa5, sizeof(Image));
    memcpy(Original, Image, sizeof(Image));
    CHECK(Rc95BcdInitializeStore(Image, sizeof(Image), Scratch, sizeof(Image)) != Rc95LdrSuccess);
    CHECK(!memcmp(Image, Original, sizeof(Image)));
    CHECK(Rc95BcdInitializeStore(Image, sizeof(Image), Scratch, sizeof(Scratch)) == Rc95LdrSuccess);
    CHECK(Rc95BcdOpenHive(Image, sizeof(Image), &Hive) == Rc95LdrSuccess);
    CHECK(Rc95BcdEnumerateObjects(&Hive, 0, 0, Visit, &Visits) == Rc95LdrSuccess && !Visits.Count);
    CHECK(Rc95BcdEnumerateActiveObjects(&Hive, Visit, &Visits) == Rc95LdrSuccess && !Visits.Count);
    CHECK(Rc95BcdCreateObject(Image, sizeof(Image), Scratch, sizeof(Scratch), Manager,
          RC95BCD_OBJECT_BOOT_MANAGER, Title, sizeof(Title), &ManagerCell) == Rc95LdrSuccess);
    CHECK(Rc95BcdCreateObject(Image, sizeof(Image), Scratch, sizeof(Scratch), Loader,
          RC95BCD_OBJECT_OS_LOADER, NULL, 0, &LoaderCell) == Rc95LdrSuccess);
    CHECK(Rc95BcdCreateObject(Image, sizeof(Image), Scratch, sizeof(Scratch), Device,
          RC95BCD_OBJECT_DEVICE_OPTIONS, NULL, 0, &DeviceCell) == Rc95LdrSuccess);
    memcpy(Original, Image, sizeof(Image));
    CHECK(Rc95BcdCreateObject(Image, sizeof(Image), Scratch, sizeof(Scratch), Loader,
          RC95BCD_OBJECT_OS_LOADER, NULL, 0, &LoaderCell) != Rc95LdrSuccess);
    CHECK(!memcmp(Image, Original, sizeof(Image)));
    CHECK(Rc95BcdOpenHive(Image, sizeof(Image), &Hive) == Rc95LdrSuccess);
    CHECK(Rc95BcdFindElement(&Hive, ManagerCell, 0x12000004u, &Value) == Rc95LdrSuccess &&
          Value.Length == sizeof(Title) && !memcmp(Value.Data, Title, sizeof(Title)));
    CHECK(Rc95BcdEnumerateObjects(&Hive, 0, 0, Visit, &Visits) == Rc95LdrSuccess && Visits.Count == 3);
    Visits.Count = 0;
    CHECK(Rc95BcdEnumerateObjects(&Hive, UINT32_MAX, RC95BCD_OBJECT_OS_LOADER, Visit, &Visits) == Rc95LdrSuccess &&
          Visits.Count == 1 && Visits.Types[0] == RC95BCD_OBJECT_OS_LOADER);
    Visits.Count = 0;
    CHECK(Rc95BcdEnumerateActiveObjects(&Hive, Visit, &Visits) == Rc95LdrSuccess && Visits.Count == 1);
    CHECK(Rc95BcdParseObjectGuid(Loader, LoaderGuid) == Rc95LdrSuccess);
    CHECK(Rc95BcdParseObjectGuid(Device, DeviceGuid) == Rc95LdrSuccess);
    memcpy(Order + 4, LoaderGuid, 16);
    CHECK(Rc95BcdUpsertElement(Image, sizeof(Image), Scratch, sizeof(Scratch), ManagerCell,
          0x24000001u, Order, sizeof(Order)) == Rc95LdrSuccess);
    CHECK(Rc95BcdUpsertElement(Image, sizeof(Image), Scratch, sizeof(Scratch), ManagerCell,
          0x23000003u, LoaderGuid, sizeof(LoaderGuid)) == Rc95LdrSuccess);
    CHECK(Rc95BcdOpenHive(Image, sizeof(Image), &Hive) == Rc95LdrSuccess);
    Visits.Count = 0;
    CHECK(Rc95BcdEnumerateActiveObjects(&Hive, Visit, &Visits) == Rc95LdrSuccess &&
          Visits.Count == 2 && Visits.Types[0] == RC95BCD_OBJECT_BOOT_MANAGER &&
          Visits.Types[1] == RC95BCD_OBJECT_OS_LOADER);
    CHECK(Rc95BcdUpsertElement(Image, sizeof(Image), Scratch, sizeof(Scratch), ManagerCell,
          0x23000003u, DeviceGuid, sizeof(DeviceGuid)) == Rc95LdrSuccess);
    CHECK(Rc95BcdOpenHive(Image, sizeof(Image), &Hive) == Rc95LdrSuccess);
    Visits.Count = 0;
    CHECK(Rc95BcdEnumerateActiveObjects(&Hive, Visit, &Visits) == Rc95LdrSuccess &&
          Visits.Count == 3 && Visits.Types[2] == RC95BCD_OBJECT_DEVICE_OPTIONS);
    puts("RC95LDR BCD detached store tests passed");
    return 0;
}
