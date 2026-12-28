#include "rc95bcd.h"

#include <string.h>

#define RC95BCD_REG_SZ 1u
#define RC95BCD_REG_BINARY 3u

static void
Rc95BcdFormatElementName(uint32_t ElementId, char Name[9])
{
    static const char Hex[] = "0123456789abcdef";
    uint32_t Index;
    for (Index = 0; Index < 8; ++Index)
        Name[Index] = Hex[(ElementId >> ((7u - Index) * 4u)) & 0x0fu];
    Name[8] = '\0';
}


static RC95LDR_STATUS
Rc95BcdEnsureSubKey(void *Image, size_t ImageSize,
                    void *Scratch, size_t ScratchSize,
                    uint32_t ParentCell, const char *Name,
                    uint32_t *ChildCell)
{
    RC95BCD_HIVE Hive;
    RC95LDR_STATUS Status;

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95BcdFindSubKey(&Hive, ParentCell, Name, ChildCell);
    if (Status == Rc95LdrSuccess)
        return Status;
    if (Status != Rc95LdrNotFound)
        return Status;

    Status = Rc95BcdCreateKeyCell(Image, ImageSize, Scratch, ScratchSize,
                                  ParentCell, Name, ChildCell);
    if (Status != Rc95LdrSuccess)
        return Status;

    /* Re-open after mutation: every view points into the mutable image and
       must not be retained across a structural operation. */
    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess)
        return Status;
    return Rc95BcdFindSubKey(&Hive, ParentCell, Name, ChildCell);
}

static RC95LDR_STATUS
Rc95BcdUpsertElementInternal(void *Image, size_t ImageSize,
                     void *Scratch, size_t ScratchSize,
                     uint32_t ObjectCell, uint32_t ElementId,
                     const void *Payload, uint32_t PayloadLength)
{
    RC95BCD_HIVE Hive;
    RC95BCD_VALUE Existing;
    RC95LDR_STATUS Status;
    uint32_t ElementsCell, ElementCell, NewValueCell, NewDataCell;
    char ElementName[9];

    if (Image == NULL || Scratch == NULL || ObjectCell == 0xffffffffu ||
        (Payload == NULL && PayloadLength != 0) ||
        ImageSize < RC95BCD_HIVE_HEADER_SIZE ||
        ScratchSize < ImageSize ||
        (uintptr_t)Image > UINTPTR_MAX - ImageSize ||
        (uintptr_t)Scratch > UINTPTR_MAX - ScratchSize ||
        ((uintptr_t)Image < (uintptr_t)Scratch + ScratchSize &&
         (uintptr_t)Scratch < (uintptr_t)Image + ImageSize))
        return Rc95LdrInvalidParameter;

    /* BCD element payloads are REG_BINARY values named "Element" beneath
       Elements\\<eight-hex-digit-element-id>. */
    Status = Rc95BcdEnsureSubKey(Image, ImageSize, Scratch, ScratchSize,
                                 ObjectCell, "Elements", &ElementsCell);
    if (Status != Rc95LdrSuccess)
        return Status;

    Rc95BcdFormatElementName(ElementId, ElementName);
    Status = Rc95BcdEnsureSubKey(Image, ImageSize, Scratch, ScratchSize,
                                 ElementsCell, ElementName, &ElementCell);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95BcdFindValue(&Hive, ElementCell, "Element", &Existing);
    if (Status == Rc95LdrSuccess)
    {
        uint32_t RegistryType = RC95BCD_REG_BINARY;
        if (Existing.Type != RegistryType)
        {
            RC95BCD_ELEMENT_VIEW View;

            /* INF-generated templates store string elements as REG_SZ.
             * Accept only well-formed legacy strings, and normalize them
             * to the same REG_BINARY representation as new elements. */
            if (Existing.Type != RC95BCD_REG_SZ ||
                ((ElementId >> 24) & 0x0fu) != Rc95BcdElementString ||
                Rc95BcdDecodeElement(ElementId, &Existing, &View) != Rc95LdrSuccess ||
                View.Kind != Rc95BcdElementString ||
                Existing.Length < 2u ||
                Existing.Data[Existing.Length - 2u] != 0 ||
                Existing.Data[Existing.Length - 1u] != 0)
                return Rc95LdrCorruptData;
        }
        return Rc95BcdReplaceValueCell(Image, ImageSize, Scratch, ScratchSize,
                                       ElementCell, "Element",
                                       RegistryType, Payload,
                                       PayloadLength, &NewValueCell,
                                       &NewDataCell);
    }
    if (Status != Rc95LdrNotFound)
        return Status;

    return Rc95BcdCreateValueCell(Image, ImageSize, Scratch, ScratchSize,
                                  ElementCell, "Element",
                                  RC95BCD_REG_BINARY,
                                  Payload, PayloadLength,
                                  &NewValueCell, &NewDataCell);
}

/* The output is a DWORD count followed by little-endian object GUIDs. */
RC95LDR_STATUS
Rc95BcdBuildDisplayOrder(const RC95BCD_HIVE *Hive, uint32_t BootManagerCell,
    const uint8_t *Guids, uint32_t GuidCount, RC95BCD_ORDER_MODE Mode,
    uint8_t Output[RC95BCD_DISPLAY_ORDER_BYTES], uint32_t *OutputLength)
{
    static const uint8_t ZeroGuid[16] = {0};
    RC95BCD_VALUE Existing;
    RC95BCD_ELEMENT_VIEW View;
    RC95LDR_STATUS Status;
    uint32_t Count = 0, Index, Prior;
    int Found = 0;

    if (!OutputLength)
        return Rc95LdrInvalidParameter;
    *OutputLength = 0;
    if (!Hive || !Guids || !Output || !GuidCount ||
        GuidCount > RC95BCD_MAX_DISPLAY_ORDER ||
        Mode < Rc95BcdOrderReplace || Mode > Rc95BcdOrderPreserve ||
        (Mode != Rc95BcdOrderReplace && GuidCount != 1))
        return Rc95LdrInvalidParameter;

    for (Index = 0; Index < GuidCount; ++Index)
    {
        const uint8_t *Guid = Guids + Index * 16u;
        if (!memcmp(Guid, ZeroGuid, 16u))
            return Rc95LdrInvalidParameter;
        for (Prior = 0; Prior < Index; ++Prior)
            if (!memcmp(Guid, Guids + Prior * 16u, 16u))
                return Rc95LdrInvalidParameter;
    }

    if (Mode == Rc95BcdOrderReplace)
    {
        Count = GuidCount;
        memcpy(Output + 4u, Guids, Count * 16u);
    }
    else
    {
        Status = Rc95BcdFindElement(Hive, BootManagerCell, 0x24000001u, &Existing);
        if (Status == Rc95LdrSuccess)
        {
            Status = Rc95BcdDecodeElement(0x24000001u, &Existing, &View);
            if (Status != Rc95LdrSuccess)
                return Status;
            if (View.Kind != Rc95BcdElementObjectList ||
                View.ItemCount > RC95BCD_MAX_DISPLAY_ORDER)
                return Rc95LdrCorruptData;

            for (Index = 0; Index < View.ItemCount; ++Index)
            {
                const uint8_t *Guid = View.Items + Index * 16u;
                if (!memcmp(Guid, ZeroGuid, 16u))
                    return Rc95LdrCorruptData;
                for (Prior = 0; Prior < Index; ++Prior)
                    if (!memcmp(Guid, View.Items + Prior * 16u, 16u))
                        return Rc95LdrCorruptData;
                if (!memcmp(Guid, Guids, 16u))
                {
                    Found = 1;
                    if (Mode != Rc95BcdOrderPreserve)
                        continue;
                }
                memcpy(Output + 4u + Count++ * 16u, Guid, 16u);
            }
        }
        else if (Status != Rc95LdrNotFound)
            return Status;

        if (!Found || Mode != Rc95BcdOrderPreserve)
        {
            if (Count == RC95BCD_MAX_DISPLAY_ORDER)
                return Rc95LdrBufferTooSmall;
            if (Mode == Rc95BcdOrderFirst)
            {
                memmove(Output + 20u, Output + 4u, Count * 16u);
                memcpy(Output + 4u, Guids, 16u);
            }
            else
                memcpy(Output + 4u + Count * 16u, Guids, 16u);
            ++Count;
        }
    }

    Output[0] = (uint8_t)Count;
    Output[1] = (uint8_t)(Count >> 8);
    Output[2] = (uint8_t)(Count >> 16);
    Output[3] = (uint8_t)(Count >> 24);
    *OutputLength = 4u + Count * 16u;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95BcdSetBootManagerSelectionInternal(void *Image, size_t ImageSize,
    void *Scratch, size_t ScratchSize, uint32_t BootManagerCell,
    const uint8_t LoaderObjectGuid[16], RC95BCD_ORDER_MODE Mode, int UpdateDefault)
{
    uint8_t OrderPayload[RC95BCD_DISPLAY_ORDER_BYTES];
    RC95BCD_HIVE Hive;
    uint32_t Length;
    RC95LDR_STATUS Status;

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95BcdBuildDisplayOrder(&Hive, BootManagerCell, LoaderObjectGuid,
                                     1u, Mode, OrderPayload, &Length);
    if (Status != Rc95LdrSuccess)
        return Status;
    Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        BootManagerCell, 0x24000001u, OrderPayload, Length);
    if (Status != Rc95LdrSuccess || !UpdateDefault)
        return Status;
    return Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        BootManagerCell, 0x23000003u, LoaderObjectGuid, 16u);
}

static int
Rc95BcdIsGuidKeyName(const char *Name)
{
    uint32_t Index;
    if (Name == NULL || strlen(Name) != 38u ||
        Name[0] != '{' || Name[37] != '}')
        return 0;
    for (Index = 1; Index < 37; ++Index)
    {
        char Ch = Name[Index];
        if (Index == 9u || Index == 14u || Index == 19u || Index == 24u)
        {
            if (Ch != '-') return 0;
        }
        else if (!((Ch >= '0' && Ch <= '9') ||
                   (Ch >= 'a' && Ch <= 'f') ||
                   (Ch >= 'A' && Ch <= 'F')))
            return 0;
    }
    return 1;
}

RC95LDR_STATUS
Rc95BcdParseObjectGuid(const char *Name, uint8_t Guid[16])
{
    static const uint8_t Map[16] = {3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    static const uint8_t Zero[16] = {0};
    unsigned Index, Pos = 1;
    if (!Guid || !Rc95BcdIsGuidKeyName(Name))
        return Rc95LdrInvalidParameter;
    for (Index = 0; Index < 16; ++Index)
    {
        unsigned Hi, Lo;
        if (Name[Pos] == '-') ++Pos;
        Hi = (unsigned char)Name[Pos++];
        Lo = (unsigned char)Name[Pos++];
        Hi = Hi <= '9' ? Hi - '0' : (Hi | 32u) - 'a' + 10u;
        Lo = Lo <= '9' ? Lo - '0' : (Lo | 32u) - 'a' + 10u;
        Guid[Map[Index]] = (uint8_t)((Hi << 4) | Lo);
    }
    return memcmp(Guid, Zero, 16u) ? Rc95LdrSuccess : Rc95LdrInvalidParameter;
}

static RC95LDR_STATUS
Rc95BcdValidateElementPayload(uint32_t ElementId,
                              uint32_t RegistryType,
                              const void *Payload,
                              uint32_t PayloadLength)
{
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;
    Value.Data = (const uint8_t *)Payload;
    Value.Length = PayloadLength;
    Value.Type = RegistryType;
    Value.KeyCell = 0;
    Value.ValueCell = 0;
    return Rc95BcdDecodeElement(ElementId, &Value, &View);
}

static RC95LDR_STATUS
Rc95BcdCreateWindowsLoaderObjectInternal(void *Image, size_t ImageSize,
                                 void *Scratch, size_t ScratchSize,
                                 uint32_t ObjectsCell,
                                 const char *ObjectGuid,
                                 const void *ApplicationDevice,
                                 uint32_t ApplicationDeviceLength,
                                 const void *OsDevice,
                                 uint32_t OsDeviceLength,
                                 const void *ApplicationPath,
                                 uint32_t ApplicationPathLength,
                                 const void *SystemRoot,
                                 uint32_t SystemRootLength,
                                 const void *LoadOptions,
                                 uint32_t LoadOptionsLength,
                                 uint32_t *ObjectCell)
{
    static const uint8_t LoaderType[4] = {0x03, 0x00, 0x20, 0x10};
    RC95BCD_HIVE Hive;
    RC95LDR_STATUS Status;
    uint32_t DescriptionCell, ElementsCell, ExistingCell;
    uint32_t ValueCell, DataCell;

    if (Image == NULL || Scratch == NULL || ObjectCell == NULL ||
        ObjectsCell == 0xffffffffu || !Rc95BcdIsGuidKeyName(ObjectGuid) ||
        ApplicationDevice == NULL || OsDevice == NULL ||
        ApplicationPath == NULL || SystemRoot == NULL ||
        (LoadOptions == NULL && LoadOptionsLength != 0) ||
        ImageSize < RC95BCD_HIVE_HEADER_SIZE || ScratchSize < ImageSize)
        return Rc95LdrInvalidParameter;

    Status = Rc95BcdValidateElementPayload(0x11000001u, 3u,
        ApplicationDevice, ApplicationDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdValidateElementPayload(0x21000001u, 3u,
        OsDevice, OsDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdValidateElementPayload(0x12000002u, RC95BCD_REG_BINARY,
        ApplicationPath, ApplicationPathLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdValidateElementPayload(0x22000002u, RC95BCD_REG_BINARY,
        SystemRoot, SystemRootLength);
    if (Status != Rc95LdrSuccess) return Status;
    if (LoadOptionsLength != 0)
    {
        Status = Rc95BcdValidateElementPayload(0x12000030u, RC95BCD_REG_BINARY,
            LoadOptions, LoadOptionsLength);
        if (Status != Rc95LdrSuccess) return Status;
    }

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdFindSubKey(&Hive, ObjectsCell, ObjectGuid, &ExistingCell);
    if (Status == Rc95LdrSuccess) return Rc95LdrAlreadyExists;
    if (Status != Rc95LdrNotFound) return Status;

    /* Mutate only a caller-owned candidate hive. On any failure the caller
       must discard that candidate and retain the original store. */
    Status = Rc95BcdCreateKeyCell(Image, ImageSize, Scratch, ScratchSize,
                                  ObjectsCell, ObjectGuid, ObjectCell);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdCreateKeyCell(Image, ImageSize, Scratch, ScratchSize,
                                  *ObjectCell, "Description", &DescriptionCell);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdCreateValueCell(Image, ImageSize, Scratch, ScratchSize,
                                    DescriptionCell, "Type", 4u,
                                    LoaderType, sizeof(LoaderType),
                                    &ValueCell, &DataCell);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdCreateKeyCell(Image, ImageSize, Scratch, ScratchSize,
                                  *ObjectCell, "Elements", &ElementsCell);
    if (Status != Rc95LdrSuccess) return Status;
    (void)ElementsCell;

    Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x11000001u, ApplicationDevice, ApplicationDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x21000001u, OsDevice, OsDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x12000002u, ApplicationPath, ApplicationPathLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x22000002u, SystemRoot, SystemRootLength);
    if (Status != Rc95LdrSuccess) return Status;
    if (LoadOptionsLength != 0)
        Status = Rc95BcdUpsertElementInternal(Image, ImageSize, Scratch, ScratchSize,
            *ObjectCell, 0x12000030u, LoadOptions, LoadOptionsLength);
    return Status;
}

/* Compound operations use two caller-owned image-sized work areas.
 * The first holds the candidate; the second serves cell-level transactions.
 * No allocation or firmware service is required. */
static RC95LDR_STATUS
Rc95BcdBeginCompound(void *Image, size_t Size, void *Scratch, size_t Capacity)
{
    if (!Image || !Scratch || Size < RC95BCD_HIVE_HEADER_SIZE ||
        Size > SIZE_MAX / 2u ||
        (uintptr_t)Image > UINTPTR_MAX - Size ||
        (uintptr_t)Scratch > UINTPTR_MAX - Capacity ||
        ((uintptr_t)Image < (uintptr_t)Scratch + Capacity &&
         (uintptr_t)Scratch < (uintptr_t)Image + Size))
        return Rc95LdrInvalidParameter;
    if (Capacity < Size * 2u) return Rc95LdrBufferTooSmall;
    memcpy(Scratch, Image, Size);
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95BcdFinishCompound(void *Image, size_t Size, void *Candidate,
                      RC95LDR_STATUS Status)
{
    RC95BCD_HIVE Hive;
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdOpenHive(Candidate, Size, &Hive);
    if (Status == Rc95LdrSuccess) memcpy(Image, Candidate, Size);
    return Status;
}

static int
Rc95BcdInputOverlaps(const void *Input, size_t Length,
                     const void *Scratch, size_t Capacity)
{
    if (!Length) return 0;
    if (!Input || (uintptr_t)Input > UINTPTR_MAX - Length ||
        (uintptr_t)Scratch > UINTPTR_MAX - Capacity) return 1;
    return (uintptr_t)Input < (uintptr_t)Scratch + Capacity &&
           (uintptr_t)Scratch < (uintptr_t)Input + Length;
}

RC95LDR_STATUS
Rc95BcdUpsertElement(void *Image, size_t ImageSize, void *Scratch,
                     size_t ScratchSize, uint32_t ObjectCell,
                     uint32_t ElementId, const void *Payload,
                     uint32_t PayloadLength)
{
    RC95LDR_STATUS Status;
    if (Rc95BcdInputOverlaps(Payload, PayloadLength, Scratch, ScratchSize))
        return Rc95LdrInvalidParameter;
    Status = Rc95BcdBeginCompound(Image, ImageSize, Scratch, ScratchSize);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElementInternal(Scratch, ImageSize,
        (uint8_t *)Scratch + ImageSize, ImageSize, ObjectCell,
        ElementId, Payload, PayloadLength);
    return Rc95BcdFinishCompound(Image, ImageSize, Scratch, Status);
}

RC95LDR_STATUS
Rc95BcdSetBootManagerSelectionEx(void *Image, size_t ImageSize,
                               void *Scratch, size_t ScratchSize,
                               uint32_t BootManagerCell,
                               const uint8_t LoaderObjectGuid[16], RC95BCD_ORDER_MODE Mode, int UpdateDefault)
{
    RC95LDR_STATUS Status;
    if (Rc95BcdInputOverlaps(LoaderObjectGuid, 16u, Scratch, ScratchSize))
        return Rc95LdrInvalidParameter;
    Status = Rc95BcdBeginCompound(Image, ImageSize, Scratch, ScratchSize);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdSetBootManagerSelectionInternal(Scratch, ImageSize,
        (uint8_t *)Scratch + ImageSize, ImageSize, BootManagerCell,
        LoaderObjectGuid, Mode, UpdateDefault);
    return Rc95BcdFinishCompound(Image, ImageSize, Scratch, Status);
}

RC95LDR_STATUS
Rc95BcdSetBootManagerSelection(void *Image, size_t ImageSize,
    void *Scratch, size_t ScratchSize, uint32_t BootManagerCell,
    const uint8_t LoaderObjectGuid[16])
{
    return Rc95BcdSetBootManagerSelectionEx(Image, ImageSize, Scratch, ScratchSize,
        BootManagerCell, LoaderObjectGuid, Rc95BcdOrderPreserve, 1);
}

RC95LDR_STATUS
Rc95BcdCreateWindowsLoaderObject(void *Image, size_t ImageSize,
    void *Scratch, size_t ScratchSize, uint32_t ObjectsCell,
    const char *ObjectGuid, const void *ApplicationDevice,
    uint32_t ApplicationDeviceLength, const void *OsDevice,
    uint32_t OsDeviceLength, const void *ApplicationPath,
    uint32_t ApplicationPathLength, const void *SystemRoot,
    uint32_t SystemRootLength, const void *LoadOptions,
    uint32_t LoadOptionsLength, uint32_t *ObjectCell)
{
    uint32_t Created = 0xffffffffu;
    RC95LDR_STATUS Status;
    if (!ObjectCell || !ObjectGuid ||
        Rc95BcdInputOverlaps(ObjectCell, sizeof(*ObjectCell), Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(ObjectCell, sizeof(*ObjectCell), Image, ImageSize) ||
        Rc95BcdInputOverlaps(ObjectGuid, strlen(ObjectGuid) + 1u, Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(ApplicationDevice, ApplicationDeviceLength, Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(OsDevice, OsDeviceLength, Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(ApplicationPath, ApplicationPathLength, Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(SystemRoot, SystemRootLength, Scratch, ScratchSize) ||
        Rc95BcdInputOverlaps(LoadOptions, LoadOptionsLength, Scratch, ScratchSize))
        return Rc95LdrInvalidParameter;
    Status = Rc95BcdBeginCompound(Image, ImageSize, Scratch, ScratchSize);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdCreateWindowsLoaderObjectInternal(Scratch, ImageSize,
        (uint8_t *)Scratch + ImageSize, ImageSize, ObjectsCell, ObjectGuid,
        ApplicationDevice, ApplicationDeviceLength, OsDevice, OsDeviceLength,
        ApplicationPath, ApplicationPathLength, SystemRoot, SystemRootLength,
        LoadOptions, LoadOptionsLength, &Created);
    Status = Rc95BcdFinishCompound(Image, ImageSize, Scratch, Status);
    if (Status == Rc95LdrSuccess) *ObjectCell = Created;
    return Status;
}
