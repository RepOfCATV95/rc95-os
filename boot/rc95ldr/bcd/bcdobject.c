#include "rc95bcd.h"

#include <string.h>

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

RC95LDR_STATUS
Rc95BcdUpsertElement(void *Image, size_t ImageSize,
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
            return Rc95LdrCorruptData;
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

/* Keep the display-order policy bounded. A malformed or unusually large
 * list is rejected rather than truncated, because truncation would silently
 * remove existing operating-system choices from the firmware menu. */
#define RC95BCD_MAX_DISPLAY_ORDER 256u

RC95LDR_STATUS
Rc95BcdSetBootManagerSelection(void *Image, size_t ImageSize,
                               void *Scratch, size_t ScratchSize,
                               uint32_t BootManagerCell,
                               const uint8_t LoaderObjectGuid[16])
{
    uint8_t OrderPayload[4u + RC95BCD_MAX_DISPLAY_ORDER * 16u];
    RC95BCD_HIVE Hive;
    RC95BCD_VALUE Existing;
    RC95BCD_ELEMENT_VIEW View;
    uint32_t Count = 0, Index;
    int Found = 0;
    RC95LDR_STATUS Status;

    if (Image == NULL || Scratch == NULL || LoaderObjectGuid == NULL ||
        BootManagerCell == 0xffffffffu)
        return Rc95LdrInvalidParameter;

    Status = Rc95BcdOpenHive(Image, ImageSize, &Hive);
    if (Status != Rc95LdrSuccess)
        return Status;

    Status = Rc95BcdFindElement(&Hive, BootManagerCell,
                                0x24000001u, &Existing);
    if (Status == Rc95LdrSuccess)
    {
        Status = Rc95BcdDecodeElement(0x24000001u, &Existing, &View);
        if (Status != Rc95LdrSuccess)
            return Status;
        if (View.Kind != Rc95BcdElementObjectList ||
            View.ItemCount > RC95BCD_MAX_DISPLAY_ORDER)
            return Rc95LdrCorruptData;

        Count = View.ItemCount;
        for (Index = 0; Index < Count; ++Index)
        {
            const uint8_t *Guid = View.Items + Index * 16u;
            uint32_t Prior;
            for (Prior = 0; Prior < Index; ++Prior)
                if (memcmp(View.Items + Prior * 16u, Guid, 16u) == 0)
                    return Rc95LdrCorruptData;
            if (memcmp(Guid, LoaderObjectGuid, 16u) == 0)
                Found = 1;
            memcpy(OrderPayload + 4u + Index * 16u, Guid, 16u);
        }
    }
    else if (Status != Rc95LdrNotFound)
        return Status;

    if (!Found)
    {
        if (Count == RC95BCD_MAX_DISPLAY_ORDER)
            return Rc95LdrBufferTooSmall;
        memcpy(OrderPayload + 4u + Count * 16u, LoaderObjectGuid, 16u);
        ++Count;
    }

    OrderPayload[0] = (uint8_t)Count;
    OrderPayload[1] = (uint8_t)(Count >> 8);
    OrderPayload[2] = (uint8_t)(Count >> 16);
    OrderPayload[3] = (uint8_t)(Count >> 24);

    /* Publish DisplayOrder first and Default second. Both edits are
     * individually transactional in memory. The caller must retain an
     * original image and commit the final image through Rc95BcdCommitToVolume
     * so a failure in either edit never reaches the active store. */
    Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
                                  BootManagerCell, 0x24000001u,
                                  OrderPayload, 4u + Count * 16u);
    if (Status != Rc95LdrSuccess)
        return Status;

    return Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
                                BootManagerCell, 0x23000003u,
                                LoaderObjectGuid, 16u);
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

RC95LDR_STATUS
Rc95BcdCreateWindowsLoaderObject(void *Image, size_t ImageSize,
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

    Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x11000001u, ApplicationDevice, ApplicationDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x21000001u, OsDevice, OsDeviceLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x12000002u, ApplicationPath, ApplicationPathLength);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
        *ObjectCell, 0x22000002u, SystemRoot, SystemRootLength);
    if (Status != Rc95LdrSuccess) return Status;
    if (LoadOptionsLength != 0)
        Status = Rc95BcdUpsertElement(Image, ImageSize, Scratch, ScratchSize,
            *ObjectCell, 0x12000030u, LoadOptions, LoadOptionsLength);
    return Status;
}
