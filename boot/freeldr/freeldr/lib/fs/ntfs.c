/*
 *  FreeLoader NTFS support
 *  Copyright (C) 2004  Filip Navara  <xnavara@volny.cz>
 *  Copyright (C) 2009-2010  Hervé Poussineau
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * Limitations:
 * - No support for compressed files.
 * - May crash on corrupted filesystem.
 */

#ifndef _M_ARM
#include <freeldr.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(FILESYSTEM);

#define TAG_NTFS_CONTEXT 'CftN'
#define TAG_NTFS_LIST 'LftN'
#define TAG_NTFS_MFT 'MftN'
#define TAG_NTFS_INDEX_REC 'IftN'
#define TAG_NTFS_BITMAP 'BftN'
#define TAG_NTFS_FILE 'FftN'
#define TAG_NTFS_VOLUME 'VftN'
#define TAG_NTFS_DATA 'DftN'

#define NTFS_MAX_ATTRIBUTE_LIST_RECURSION 8

typedef struct _NTFS_VOLUME_INFO
{
    NTFS_BOOTSECTOR BootSector;
    ULONG ClusterSize;
    ULONG MftRecordSize;
    ULONG IndexRecordSize;
    PNTFS_MFT_RECORD MasterFileTable;
    /* FIXME: MFTContext is never freed. */
    PNTFS_ATTR_CONTEXT MFTContext;
    ULONG DeviceId;
    PUCHAR TemporarySector;
} NTFS_VOLUME_INFO;

PNTFS_VOLUME_INFO NtfsVolumes[MAX_FDS];

static ULONGLONG NtfsGetAttributeSize(PNTFS_ATTR_RECORD AttrRecord)
{
    if (AttrRecord->IsNonResident)
        return AttrRecord->NonResident.DataSize;
    else
        return AttrRecord->Resident.ValueLength;
}

static BOOLEAN NtfsDecodeRun(
    _Inout_ PUCHAR *DataRun,
    _In_ PUCHAR DataRunEnd,
    _Out_ PLONGLONG DataRunOffset,
    _Out_ PULONGLONG DataRunLength,
    _Out_ PBOOLEAN EndOfRuns,
    _Out_ PBOOLEAN SparseRun)
{
    UCHAR Header;
    UCHAR OffsetSize;
    UCHAR LengthSize;
    ULONGLONG EncodedOffset = 0;
    ULONG Index;

    if (DataRun == NULL || *DataRun == NULL || DataRunEnd == NULL ||
        DataRunOffset == NULL || DataRunLength == NULL ||
        EndOfRuns == NULL || SparseRun == NULL ||
        *DataRun >= DataRunEnd)
    {
        return FALSE;
    }

    Header = *(*DataRun)++;
    *EndOfRuns = (Header == 0);
    *DataRunOffset = 0;
    *DataRunLength = 0;
    *SparseRun = FALSE;
    if (*EndOfRuns)
        return TRUE;

    OffsetSize = Header >> 4;
    LengthSize = Header & 0x0F;
    if (LengthSize == 0 || LengthSize > sizeof(ULONGLONG) ||
        OffsetSize > sizeof(ULONGLONG) ||
        (SIZE_T)(DataRunEnd - *DataRun) < (SIZE_T)LengthSize + OffsetSize)
    {
        return FALSE;
    }

    for (Index = 0; Index < LengthSize; ++Index)
        *DataRunLength |= ((ULONGLONG)(*DataRun)[Index]) << (Index * 8);
    *DataRun += LengthSize;

    if (*DataRunLength == 0)
        return FALSE;

    if (OffsetSize == 0)
    {
        *SparseRun = TRUE;
        *DataRunOffset = 0;
    }
    else
    {
        for (Index = 0; Index < OffsetSize; ++Index)
            EncodedOffset |= ((ULONGLONG)(*DataRun)[Index]) << (Index * 8);

        if (OffsetSize < sizeof(ULONGLONG) &&
            ((*DataRun)[OffsetSize - 1] & 0x80) != 0)
        {
            EncodedOffset |= (~0ULL) << (OffsetSize * 8);
        }

        *DataRunOffset = (LONGLONG)EncodedOffset;
        *DataRun += OffsetSize;
    }

    return TRUE;
}
static PNTFS_ATTR_CONTEXT NtfsPrepareAttributeContext(PNTFS_ATTR_RECORD AttrRecord)
{
    PNTFS_ATTR_CONTEXT Context;

    Context = FrLdrTempAlloc(FIELD_OFFSET(NTFS_ATTR_CONTEXT, Record) + AttrRecord->Length,
                             TAG_NTFS_CONTEXT);
    RtlCopyMemory(&Context->Record, AttrRecord, AttrRecord->Length);
    if (AttrRecord->IsNonResident)
    {
        /* Run-list decoding is deferred until the bounded read path. */
        Context->CacheRun = NULL;
        Context->CacheRunOffset = 0;
        Context->CacheRunLength = 0;
        Context->CacheRunStartLCN = 0;
        Context->CacheRunLastLCN = 0;
        Context->CacheRunCurrentOffset = 0;
    }

    return Context;
}

static VOID NtfsReleaseAttributeContext(PNTFS_ATTR_CONTEXT Context)
{
    FrLdrTempFree(Context, TAG_NTFS_CONTEXT);
}

static BOOLEAN NtfsDiskRead(PNTFS_VOLUME_INFO Volume, ULONGLONG Offset, ULONGLONG Length, PCHAR Buffer)
{
    LARGE_INTEGER Position;
    ULONG Count;
    ULONG ReadLength;
    ARC_STATUS Status;

    TRACE("NtfsDiskRead - Offset: %I64u Length: %I64u\n", Offset, Length);

    if (Volume == NULL || Buffer == NULL ||
        Volume->BootSector.BytesPerSector < 512 ||
        (Volume->BootSector.BytesPerSector &
         (Volume->BootSector.BytesPerSector - 1)) != 0 ||
        Volume->BootSector.VolumeSectorCount == 0 ||
        Volume->BootSector.VolumeSectorCount >
            (~(ULONGLONG)0) / Volume->BootSector.BytesPerSector ||
        Length > MAXULONG ||
        Offset > (ULONGLONG)MAXLONGLONG ||
        Length > (ULONGLONG)MAXLONGLONG - Offset)
    {
        return FALSE;
    }

    {
        ULONGLONG VolumeBytes =
            Volume->BootSector.VolumeSectorCount *
            Volume->BootSector.BytesPerSector;

        if (Offset > VolumeBytes || Length > VolumeBytes - Offset)
            return FALSE;
    }

    /* ArcRead/ArcSeek use ULONG lengths and signed LARGE_INTEGER offsets. */
    if (Length == 0)
        return TRUE;

    //
    // I. Read partial first sector if needed
    //
    if (Offset % Volume->BootSector.BytesPerSector)
    {
        Position.QuadPart = Offset & ~(Volume->BootSector.BytesPerSector - 1);
        Status = ArcSeek(Volume->DeviceId, &Position, SeekAbsolute);
        if (Status != ESUCCESS)
            return FALSE;
        Status = ArcRead(Volume->DeviceId, Volume->TemporarySector, Volume->BootSector.BytesPerSector, &Count);
        if (Status != ESUCCESS || Count != Volume->BootSector.BytesPerSector)
            return FALSE;
        ReadLength = (USHORT)min(Length, Volume->BootSector.BytesPerSector - (Offset % Volume->BootSector.BytesPerSector));

        //
        // Copy interesting data
        //
        RtlCopyMemory(Buffer,
                      &Volume->TemporarySector[Offset % Volume->BootSector.BytesPerSector],
                      ReadLength);

        //
        // Move to unfilled buffer part
        //
        Buffer += ReadLength;
        Length -= ReadLength;
        Offset += ReadLength;
    }

    //
    // II. Read all complete blocks
    //
    if (Length >= Volume->BootSector.BytesPerSector)
    {
        Position.QuadPart = Offset;
        Status = ArcSeek(Volume->DeviceId, &Position, SeekAbsolute);
        if (Status != ESUCCESS)
            return FALSE;
        ReadLength = Length & ~(Volume->BootSector.BytesPerSector - 1);
        Status = ArcRead(Volume->DeviceId, Buffer, ReadLength, &Count);
        if (Status != ESUCCESS || Count != ReadLength)
            return FALSE;

        //
        // Move to unfilled buffer part
        //
        Buffer += ReadLength;
        Length -= ReadLength;
        Offset += ReadLength;
    }

    //
    // III. Read the rest of data
    //
    if (Length)
    {
        Position.QuadPart = Offset;
        Status = ArcSeek(Volume->DeviceId, &Position, SeekAbsolute);
        if (Status != ESUCCESS)
            return FALSE;
        Status = ArcRead(Volume->DeviceId, Buffer, (ULONG)Length, &Count);
        if (Status != ESUCCESS || Count != Length)
            return FALSE;
    }

    return TRUE;
}

static ULONG NtfsReadAttribute(
    PNTFS_VOLUME_INFO Volume,
    PNTFS_ATTR_CONTEXT Context,
    ULONGLONG Offset,
    PCHAR Buffer,
    ULONG Length)
{
    PUCHAR DataRun;
    PUCHAR DataRunEnd;
    LONGLONG DataRunOffset;
    LONGLONG LastLCN = 0;
    LONGLONG DataRunStartLCN;
    ULONGLONG DataRunLength;
    ULONGLONG CurrentOffset = 0;
    ULONGLONG AttributeSize;
    ULONGLONG RunBytes;
    ULONG ReadLength;
    ULONG AlreadyRead = 0;
    BOOLEAN EndOfRuns;
    BOOLEAN SparseRun;

    if (Volume == NULL || Context == NULL || Buffer == NULL || Length == 0 ||
        Volume->ClusterSize == 0)
    {
        return 0;
    }

    AttributeSize = NtfsGetAttributeSize(&Context->Record);
    if (Offset >= AttributeSize)
        return 0;
    if ((ULONGLONG)Length > AttributeSize - Offset)
        Length = (ULONG)(AttributeSize - Offset);

    if (!Context->Record.IsNonResident)
    {
        ULONG ValueOffset = Context->Record.Resident.ValueOffset;
        ULONG ValueLength = Context->Record.Resident.ValueLength;

        if (ValueOffset > Context->Record.Length ||
            ValueLength > Context->Record.Length - ValueOffset ||
            Offset > ValueLength ||
            Length > ValueLength - (ULONG)Offset)
        {
            return 0;
        }

        RtlCopyMemory(Buffer,
                      (PCHAR)&Context->Record + ValueOffset + (ULONG)Offset,
                      Length);
        return Length;
    }

    if (Context->Record.Length <
            FIELD_OFFSET(NTFS_ATTR_RECORD, NonResident.MappingPairsOffset) +
            sizeof(Context->Record.NonResident.MappingPairsOffset) ||
        Context->Record.NonResident.MappingPairsOffset >= Context->Record.Length ||
        Volume->BootSector.SectorsPerCluster == 0 ||
        Volume->BootSector.VolumeSectorCount == 0)
    {
        return 0;
    }

    DataRun = (PUCHAR)&Context->Record + Context->Record.NonResident.MappingPairsOffset;
    DataRunEnd = (PUCHAR)&Context->Record + Context->Record.Length;

    /* Walk only mapping pairs contained in this attribute. */
    for (;;)
    {
        if (!NtfsDecodeRun(&DataRun, DataRunEnd,
                           &DataRunOffset, &DataRunLength, &EndOfRuns, &SparseRun) ||
            EndOfRuns ||
            DataRunLength > (~(ULONGLONG)0) / Volume->ClusterSize)
        {
            return 0;
        }

        RunBytes = DataRunLength * Volume->ClusterSize;
        if (RunBytes == 0 || CurrentOffset > (~(ULONGLONG)0) - RunBytes)
            return 0;

        if (SparseRun)
        {
            DataRunStartLCN = -1;
        }
        else
        {
            if ((DataRunOffset > 0 && LastLCN > MAXLONGLONG - DataRunOffset) ||
                (DataRunOffset < 0 && LastLCN < -MAXLONGLONG - DataRunOffset))
            {
                return 0;
            }

            LastLCN += DataRunOffset;
            if (LastLCN < 0 ||
                (ULONGLONG)LastLCN >= Volume->BootSector.VolumeSectorCount /
                                           Volume->BootSector.SectorsPerCluster ||
                DataRunLength > Volume->BootSector.VolumeSectorCount /
                                    Volume->BootSector.SectorsPerCluster -
                                    (ULONGLONG)LastLCN)
            {
                return 0;
            }
            DataRunStartLCN = LastLCN;
        }

        if (Offset >= CurrentOffset && Offset - CurrentOffset < RunBytes)
            break;

        CurrentOffset += RunBytes;
    }

    while (Length > 0)
    {
        ULONGLONG RunRemaining = DataRunLength * Volume->ClusterSize -
                                 (Offset - CurrentOffset);
        ReadLength = (ULONG)min((ULONGLONG)Length, RunRemaining);

        if (DataRunStartLCN == -1)
        {
            RtlZeroMemory(Buffer, ReadLength);
        }
        else
        {
            ULONGLONG DiskOffset;
            if ((ULONGLONG)DataRunStartLCN > (~(ULONGLONG)0) / Volume->ClusterSize)
                break;

            DiskOffset = (ULONGLONG)DataRunStartLCN * Volume->ClusterSize;
            if (Offset - CurrentOffset > (~(ULONGLONG)0) - DiskOffset ||
                !NtfsDiskRead(Volume,
                              DiskOffset + (Offset - CurrentOffset),
                              ReadLength,
                              Buffer))
            {
                break;
            }
        }

        Length -= ReadLength;
        Buffer += ReadLength;
        AlreadyRead += ReadLength;
        Offset += ReadLength;

        if (Length == 0 || ReadLength != RunRemaining)
            break;

        CurrentOffset += DataRunLength * Volume->ClusterSize;
        if (!NtfsDecodeRun(&DataRun, DataRunEnd,
                           &DataRunOffset, &DataRunLength, &EndOfRuns, &SparseRun) ||
            EndOfRuns ||
            DataRunLength > (~(ULONGLONG)0) / Volume->ClusterSize)
        {
            break;
        }

        if (SparseRun)
        {
            DataRunStartLCN = -1;
        }
        else
        {
            if ((DataRunOffset > 0 && LastLCN > MAXLONGLONG - DataRunOffset) ||
                (DataRunOffset < 0 && LastLCN < -MAXLONGLONG - DataRunOffset))
            {
                break;
            }

            LastLCN += DataRunOffset;
            if (LastLCN < 0 ||
                (ULONGLONG)LastLCN >= Volume->BootSector.VolumeSectorCount /
                                           Volume->BootSector.SectorsPerCluster ||
                DataRunLength > Volume->BootSector.VolumeSectorCount /
                                    Volume->BootSector.SectorsPerCluster -
                                    (ULONGLONG)LastLCN)
            {
                break;
            }
            DataRunStartLCN = LastLCN;
        }
    }

    return AlreadyRead;
}

static PNTFS_ATTR_CONTEXT NtfsFindAttributeHelper(
    PNTFS_VOLUME_INFO Volume,
    ULONGLONG CurrentMftIndex,
    PNTFS_ATTR_RECORD AttrRecord,
    PNTFS_ATTR_RECORD AttrRecordEnd,
    ULONG Type,
    const WCHAR *Name,
    ULONG NameLength,
    ULONG RecursionLimit,
    ULONG Instance);
static BOOLEAN NtfsReadMftRecord(PNTFS_VOLUME_INFO Volume, ULONGLONG MFTIndex, PNTFS_MFT_RECORD Buffer);

static PNTFS_ATTR_CONTEXT NtfsFindAttributeHelperList(
    PNTFS_VOLUME_INFO Volume,
    ULONGLONG ParentMftIndex,
    PNTFS_ATTR_LIST_ATTR AttrListRecord,
    PNTFS_ATTR_LIST_ATTR AttrListRecordEnd,
    ULONG Type,
    const WCHAR *Name,
    ULONG NameLength,
    ULONG RecursionLimit)
{
    ULONGLONG PrevMftIndex = -1;
    PNTFS_ATTR_CONTEXT Context = NULL;
    PNTFS_MFT_RECORD MftRecord;
    if (RecursionLimit < 1)
        return NULL;

    MftRecord = FrLdrTempAlloc(Volume->MftRecordSize, TAG_NTFS_MFT);
    if (!MftRecord)
        return NULL;

    while (AttrListRecord < AttrListRecordEnd)
    {
        ULONGLONG MftIndex = AttrListRecord->BaseFileRef & NTFS_MFT_MASK;
        ULONG AttrType = AttrListRecord->Type;
        ULONG AttrId = AttrListRecord->AttrId;

        if (AttrType == NTFS_ATTR_TYPE_END)
            break;

        TRACE("RecursionLimit = %u, AttrType = 0x%x, MftIndex = %I64u\n", RecursionLimit, AttrType, MftIndex);

        if (MftIndex == ParentMftIndex)
        {
            TRACE("Skipping unnecessary recursion level!\n");
            goto skip;
        }

        if (AttrType == Type &&
            AttrListRecord->NameLength == NameLength)
        {
            PWCHAR AttrListName;

            AttrListName = (PWCHAR)((PCHAR)AttrListRecord + AttrListRecord->NameOffset);
            if (RtlEqualMemory(AttrListName, Name, NameLength * sizeof(WCHAR)))
            {
                PNTFS_ATTR_RECORD AttrRecord;
                PNTFS_ATTR_RECORD AttrRecordEnd;

                if (PrevMftIndex != MftIndex)
                {
                    PrevMftIndex = MftIndex;
                    if (!NtfsReadMftRecord(Volume, MftIndex, MftRecord))
                        goto skip;
                }

                AttrRecord = (PNTFS_ATTR_RECORD)((PCHAR)MftRecord + MftRecord->AttributesOffset);
                AttrRecordEnd = (PNTFS_ATTR_RECORD)((PCHAR)MftRecord + Volume->MftRecordSize);

                Context = NtfsFindAttributeHelper(Volume, MftIndex,
                                                  AttrRecord, AttrRecordEnd,
                                                  Type, Name, NameLength,
                                                  RecursionLimit - 1, AttrId);
                if (Context)
                    break;
            }
        }

skip:
        if (AttrListRecord->RecLength == 0)
            break;
        AttrListRecord = (PNTFS_ATTR_LIST_ATTR)((PCHAR)AttrListRecord + AttrListRecord->RecLength);
    }

    if (MftRecord)
        FrLdrTempFree(MftRecord, TAG_NTFS_MFT);

    return Context;
}

static PNTFS_ATTR_CONTEXT NtfsFindAttributeHelper(
    PNTFS_VOLUME_INFO Volume,
    ULONGLONG CurrentMftIndex,
    PNTFS_ATTR_RECORD AttrRecord,
    PNTFS_ATTR_RECORD AttrRecordEnd,
    ULONG Type,
    const WCHAR *Name,
    ULONG NameLength,
    ULONG RecursionLimit,
    ULONG Instance)
{
    PNTFS_ATTR_CONTEXT Context = NULL;
    PNTFS_ATTR_CONTEXT ListContext = NULL;
    PVOID ListBuffer = NULL;
    ULONGLONG ListSize = 0;
    if (RecursionLimit < 1)
        return NULL;

    while (AttrRecord < AttrRecordEnd)
    {
        ULONG AttrType = AttrRecord->Type;
        ULONG AttrInstance = AttrRecord->Instance;

        if (AttrType == NTFS_ATTR_TYPE_END)
            break;

        TRACE("RecursionLimit = %u, AttrType = 0x%x\n", RecursionLimit, AttrType);

        if (ListContext)
            NtfsReleaseAttributeContext(ListContext);
        if (ListBuffer)
            FrLdrTempFree(ListBuffer, TAG_NTFS_LIST);

        ListContext = ListBuffer = NULL;

        /* Limit the $ATTRIBUTE_LIST recursion or else infinity loop */
        if (AttrType != Type && AttrType == NTFS_ATTR_TYPE_ATTRIBUTE_LIST && RecursionLimit >= 2)
        {
            PNTFS_ATTR_LIST_ATTR ListAttrRecord;
            PNTFS_ATTR_LIST_ATTR ListAttrRecordEnd;

            ListContext = NtfsPrepareAttributeContext(AttrRecord);

            ListSize = NtfsGetAttributeSize(&ListContext->Record);
            if (ListSize <= 0xFFFFFFFF)
                ListBuffer = FrLdrTempAlloc((ULONG)ListSize, TAG_NTFS_LIST);
            else
                ListBuffer = NULL;

            if (!ListBuffer)
            {
                TRACE("Failed to allocate memory: %x\n", (ULONG)ListSize);
                goto skip;
            }

            ListAttrRecord = (PNTFS_ATTR_LIST_ATTR)ListBuffer;
            ListAttrRecordEnd = (PNTFS_ATTR_LIST_ATTR)((PCHAR)ListBuffer + ListSize);

            if (NtfsReadAttribute(Volume, ListContext, 0, ListBuffer, (ULONG)ListSize) == ListSize)
            {
                Context = NtfsFindAttributeHelperList(Volume, CurrentMftIndex,
                                                      ListAttrRecord, ListAttrRecordEnd,
                                                      Type, Name, NameLength,
                                                      RecursionLimit - 1);

                if (Context != NULL)
                    break;
            }
        }

        if (AttrType == Type &&
            AttrRecord->NameLength == NameLength &&
            /* HACK for ntfs3 driver on linux! Because the ntfs3 likes to generate invalid
             * attribute size when mft record increases and I don't know how I will handle this */
            NtfsGetAttributeSize(AttrRecord) != 0 &&
            (Instance == (ULONG)-1 || AttrInstance == Instance))
        {
            PWCHAR AttrName;

            AttrName = (PWCHAR)((PCHAR)AttrRecord + AttrRecord->NameOffset);
            if (RtlEqualMemory(AttrName, Name, NameLength * sizeof(WCHAR)))
            {
                /* Found it, fill up the context and return */
                Context = NtfsPrepareAttributeContext(AttrRecord);
                break;
            }
        }

skip:
        if (AttrRecord->Length == 0)
            break;
        AttrRecord = (PNTFS_ATTR_RECORD)((PCHAR)AttrRecord + AttrRecord->Length);
    }

    if (ListContext)
        NtfsReleaseAttributeContext(ListContext);
    if (ListBuffer)
        FrLdrTempFree(ListBuffer, TAG_NTFS_LIST);

    return Context;
}

static PNTFS_ATTR_CONTEXT NtfsFindAttribute(PNTFS_VOLUME_INFO Volume, PNTFS_MFT_RECORD MftRecord, ULONGLONG MftIndex, ULONG Type, const WCHAR *Name)
{
    PNTFS_ATTR_RECORD AttrRecord;
    PNTFS_ATTR_RECORD AttrRecordEnd;
    ULONG NameLength;

    AttrRecord = (PNTFS_ATTR_RECORD)((PCHAR)MftRecord + MftRecord->AttributesOffset);
    AttrRecordEnd = (PNTFS_ATTR_RECORD)((PCHAR)MftRecord + Volume->MftRecordSize);
    for (NameLength = 0; Name[NameLength] != 0; NameLength++)
        ;

    return NtfsFindAttributeHelper(Volume, MftIndex, AttrRecord, AttrRecordEnd, Type, Name, NameLength, NTFS_MAX_ATTRIBUTE_LIST_RECURSION, -1);
}

static BOOLEAN NtfsFixupRecord(PNTFS_VOLUME_INFO Volume, PNTFS_RECORD Record)
{
    USHORT *USA;
    USHORT USANumber;
    USHORT USACount;
    USHORT *Block;

    USA = (USHORT*)((PCHAR)Record + Record->USAOffset);
    USANumber = *(USA++);
    USACount = Record->USACount - 1; /* Exclude the USA Number. */
    Block = (USHORT*)((PCHAR)Record + Volume->BootSector.BytesPerSector - 2);

    while (USACount)
    {
        if (*Block != USANumber)
            return FALSE;
        *Block = *(USA++);
        Block = (USHORT*)((PCHAR)Block + Volume->BootSector.BytesPerSector);
        USACount--;
    }

    return TRUE;
}

static BOOLEAN NtfsReadMftRecord(PNTFS_VOLUME_INFO Volume, ULONGLONG MFTIndex, PNTFS_MFT_RECORD Buffer)
{
    ULONGLONG BytesRead;

    BytesRead = NtfsReadAttribute(Volume, Volume->MFTContext, MFTIndex * Volume->MftRecordSize, (PCHAR)Buffer, Volume->MftRecordSize);
    if (BytesRead != Volume->MftRecordSize)
        return FALSE;

    /* Apply update sequence array fixups. */
    return NtfsFixupRecord(Volume, (PNTFS_RECORD)Buffer);
}

#if DBG
VOID NtfsPrintFile(PNTFS_INDEX_ENTRY IndexEntry)
{
    PWCHAR FileName;
    UCHAR FileNameLength;
    CHAR AnsiFileName[256];
    UCHAR i;

    FileName = IndexEntry->FileName.FileName;
    FileNameLength = min(IndexEntry->FileName.FileNameLength, 255);

    for (i = 0; i < FileNameLength; i++)
        AnsiFileName[i] = (CHAR)FileName[i];
    AnsiFileName[i] = 0;

    TRACE("- %s (%x)\n", AnsiFileName, (IndexEntry->Data.Directory.IndexedFile & NTFS_MFT_MASK));
}
#endif

static BOOLEAN
NtfsCompareFileName(
    _In_ PCCH FileName,
    _In_ SIZE_T FileNameLen,
    _In_ PNTFS_INDEX_ENTRY IndexEntry)
{
    PWCHAR EntryFileName;
    UCHAR EntryFileNameLength;
    UCHAR i;

    EntryFileName = IndexEntry->FileName.FileName;
    EntryFileNameLength = IndexEntry->FileName.FileNameLength;

#if DBG
    TRACE("%s ", FileName);
    NtfsPrintFile(IndexEntry);
#endif

    if (FileNameLen != EntryFileNameLength)
        return FALSE;

    /*
     * Always perform case-insensitive comparison for file names.
     * This is necessary, because when modifying e.g. on Linux a Windows NTFS
     * partition formatted with Windows itself, the NTLDR/BOOTMGR will boot
     * normally ignoring the case of the paths.
     */
    for (i = 0; i < EntryFileNameLength; i++)
    {
        if (tolower(EntryFileName[i]) != tolower(FileName[i]))
            return FALSE;
    }

    return TRUE;
}

static BOOLEAN
NtfsFindMftRecord(
    _In_ PNTFS_VOLUME_INFO Volume,
    _In_ ULONGLONG MFTIndex,
    _In_ PCSTR FileName,
    _Out_ PULONGLONG OutMFTIndex,
    _Out_ PULONG FileAttributes)
{
    PNTFS_MFT_RECORD MftRecord;
    //ULONG Magic;
    PNTFS_ATTR_CONTEXT IndexRootCtx;
    PNTFS_ATTR_CONTEXT IndexBitmapCtx;
    PNTFS_ATTR_CONTEXT IndexAllocationCtx;
    PNTFS_INDEX_ROOT IndexRoot;
    ULONGLONG BitmapDataSize;
    ULONGLONG IndexAllocationSize;
    PCHAR BitmapData;
    PCHAR IndexRecord;
    PNTFS_INDEX_ENTRY IndexEntry, IndexEntryEnd;
    ULONG RecordOffset;
    ULONG IndexBlockSize;
    SIZE_T FileNameLen;
    BOOLEAN IndexRootEndFound;

    FileNameLen = strlen(FileName);

    MftRecord = FrLdrTempAlloc(Volume->MftRecordSize, TAG_NTFS_MFT);
    if (MftRecord == NULL)
    {
        return FALSE;
    }

    if (NtfsReadMftRecord(Volume, MFTIndex, MftRecord))
    {
        //Magic = MftRecord->Magic;

        IndexRootCtx = NtfsFindAttribute(Volume, MftRecord, MFTIndex, NTFS_ATTR_TYPE_INDEX_ROOT, L"$I30");
        if (IndexRootCtx == NULL)
        {
            FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
            return FALSE;
        }

        IndexRecord = FrLdrTempAlloc(Volume->IndexRecordSize, TAG_NTFS_INDEX_REC);
        if (IndexRecord == NULL)
        {
            FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
            return FALSE;
        }

        /*
         * $I30 INDEX_ROOT is resident. Its ValueLength, not the volume's
         * index-record size, is the authoritative readable boundary.
         */
        if (IndexRootCtx->Record.IsNonResident ||
            IndexRootCtx->Record.Length <
                FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.ValueOffset) +
                sizeof(IndexRootCtx->Record.Resident.ValueOffset) ||
            IndexRootCtx->Record.Resident.ValueOffset >
                IndexRootCtx->Record.Length ||
            IndexRootCtx->Record.Resident.ValueLength >
                IndexRootCtx->Record.Length -
                    IndexRootCtx->Record.Resident.ValueOffset ||
            IndexRootCtx->Record.Resident.ValueLength <
                sizeof(NTFS_INDEX_ROOT) ||
            IndexRootCtx->Record.Resident.ValueLength >
                Volume->IndexRecordSize)
        {
            TRACE("Invalid $I30 INDEX_ROOT attribute bounds\n");
            NtfsReleaseAttributeContext(IndexRootCtx);
            FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
            FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
            return FALSE;
        }

        if (NtfsReadAttribute(Volume, IndexRootCtx, 0, IndexRecord,
                             IndexRootCtx->Record.Resident.ValueLength) !=
            IndexRootCtx->Record.Resident.ValueLength)
        {
            TRACE("Failed to read complete $I30 INDEX_ROOT\n");
            NtfsReleaseAttributeContext(IndexRootCtx);
            FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
            FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
            return FALSE;
        }

        IndexRoot = (PNTFS_INDEX_ROOT)IndexRecord;
        {
            ULONG HeaderOffset = FIELD_OFFSET(NTFS_INDEX_ROOT, IndexHeader);
            ULONG ValueLength = IndexRootCtx->Record.Resident.ValueLength;
            ULONG EntriesOffset = IndexRoot->IndexHeader.EntriesOffset;
            ULONG IndexLength = IndexRoot->IndexHeader.IndexLength;

            if (IndexRoot->Type != NTFS_ATTR_TYPE_FILENAME ||
                (IndexRoot->IndexHeader.Flags & ~NTFS_LARGE_INDEX) != 0 ||
                EntriesOffset < sizeof(NTFS_INDEX_HEADER) ||
                EntriesOffset > IndexLength ||
                IndexLength > ValueLength - HeaderOffset ||
                IndexRoot->IndexHeader.AllocatedSize < IndexLength ||
                IndexRoot->IndexBlockSize != Volume->IndexRecordSize)
            {
                TRACE("Invalid $I30 INDEX_ROOT header\n");
                NtfsReleaseAttributeContext(IndexRootCtx);
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }

            IndexEntry = (PNTFS_INDEX_ENTRY)
                ((PCHAR)&IndexRoot->IndexHeader + EntriesOffset);
            IndexEntryEnd = (PNTFS_INDEX_ENTRY)
                ((PCHAR)&IndexRoot->IndexHeader + IndexLength);
        }
        NtfsReleaseAttributeContext(IndexRootCtx);

        TRACE("IndexRecordSize: %x IndexBlockSize: %x\n",
              Volume->IndexRecordSize, IndexRoot->IndexBlockSize);

        IndexRootEndFound = FALSE;
        while ((PCHAR)IndexEntry < (PCHAR)IndexEntryEnd)
        {
            ULONG EntryLength;
            ULONG FileNameLength;
            ULONG MinimumKeyLength;

            if ((ULONG)((PCHAR)IndexEntryEnd - (PCHAR)IndexEntry) <
                FIELD_OFFSET(NTFS_INDEX_ENTRY, FileName))
            {
                TRACE("Truncated $I30 INDEX_ROOT entry header\n");
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }
            EntryLength = IndexEntry->Length;

            if (EntryLength < FIELD_OFFSET(NTFS_INDEX_ENTRY, FileName) ||
                EntryLength > (ULONG)((PCHAR)IndexEntryEnd -
                                      (PCHAR)IndexEntry) ||
                IndexEntry->KeyLength > EntryLength -
                    FIELD_OFFSET(NTFS_INDEX_ENTRY, FileName))
            {
                TRACE("Invalid $I30 INDEX_ROOT entry bounds\n");
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }

            if (IndexEntry->Flags & NTFS_INDEX_ENTRY_END)
            {
                IndexRootEndFound = TRUE;
                break;
            }

            if (IndexEntry->KeyLength <
                FIELD_OFFSET(NTFS_FILE_NAME_ATTR, FileNameLength) +
                sizeof(IndexEntry->FileName.FileNameLength))
            {
                TRACE("Truncated $I30 INDEX_ROOT filename key\n");
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }

            FileNameLength = IndexEntry->FileName.FileNameLength;
            MinimumKeyLength =
                FIELD_OFFSET(NTFS_FILE_NAME_ATTR, FileName) +
                FileNameLength * sizeof(WCHAR);
            if (IndexEntry->KeyLength < MinimumKeyLength)
            {
                TRACE("Invalid $I30 INDEX_ROOT filename length\n");
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }

            if (NtfsCompareFileName(FileName, FileNameLen, IndexEntry))
            {
                *OutMFTIndex = (IndexEntry->Data.Directory.IndexedFile & NTFS_MFT_MASK);
                *FileAttributes = IndexEntry->FileName.FileAttributes;
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return TRUE;
            }
            IndexEntry = (PNTFS_INDEX_ENTRY)((PCHAR)IndexEntry + EntryLength);
        }

        if (!IndexRootEndFound)
        {
            TRACE("Missing $I30 INDEX_ROOT end entry\n");
            FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
            FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
            return FALSE;
        }

        if (IndexRoot->IndexHeader.Flags & NTFS_LARGE_INDEX)
        {
            TRACE("Large Index!\n");

            IndexBlockSize = IndexRoot->IndexBlockSize;

            IndexBitmapCtx = NtfsFindAttribute(Volume, MftRecord, MFTIndex, NTFS_ATTR_TYPE_BITMAP, L"$I30");
            if (IndexBitmapCtx == NULL)
            {
                TRACE("Corrupted filesystem!\n");
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }
            BitmapDataSize = NtfsGetAttributeSize(&IndexBitmapCtx->Record);
            TRACE("BitmapDataSize: %x\n", (ULONG)BitmapDataSize);
            if(BitmapDataSize <= 0xFFFFFFFF)
                BitmapData = FrLdrTempAlloc((ULONG)BitmapDataSize, TAG_NTFS_BITMAP);
            else
                BitmapData = NULL;

            if (BitmapData == NULL)
            {
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }
            NtfsReadAttribute(Volume, IndexBitmapCtx, 0, BitmapData, (ULONG)BitmapDataSize);
            NtfsReleaseAttributeContext(IndexBitmapCtx);

            IndexAllocationCtx = NtfsFindAttribute(Volume, MftRecord, MFTIndex, NTFS_ATTR_TYPE_INDEX_ALLOCATION, L"$I30");
            if (IndexAllocationCtx == NULL)
            {
                TRACE("Corrupted filesystem!\n");
                FrLdrTempFree(BitmapData, TAG_NTFS_BITMAP);
                FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                return FALSE;
            }
            IndexAllocationSize = NtfsGetAttributeSize(&IndexAllocationCtx->Record);

            RecordOffset = 0;

            for (;;)
            {
                TRACE("RecordOffset: %x IndexAllocationSize: %x\n", RecordOffset, IndexAllocationSize);
                for (; RecordOffset < IndexAllocationSize;)
                {
                    UCHAR Bit = 1 << ((RecordOffset / IndexBlockSize) & 7);
                    ULONG Byte = (RecordOffset / IndexBlockSize) >> 3;
                    if ((BitmapData[Byte] & Bit))
                        break;
                    RecordOffset += IndexBlockSize;
                }

                if (RecordOffset >= IndexAllocationSize)
                {
                    break;
                }

                NtfsReadAttribute(Volume, IndexAllocationCtx, RecordOffset, IndexRecord, IndexBlockSize);

                if (!NtfsFixupRecord(Volume, (PNTFS_RECORD)IndexRecord))
                {
                    break;
                }

                /* FIXME */
                IndexEntry = (PNTFS_INDEX_ENTRY)(IndexRecord + 0x18 + *(USHORT *)(IndexRecord + 0x18));
                IndexEntryEnd = (PNTFS_INDEX_ENTRY)(IndexRecord + IndexBlockSize);

                while (IndexEntry < IndexEntryEnd &&
                       !(IndexEntry->Flags & NTFS_INDEX_ENTRY_END))
                {
                    if (NtfsCompareFileName(FileName, FileNameLen, IndexEntry))
                    {
                        TRACE("File found\n");
                        *OutMFTIndex = (IndexEntry->Data.Directory.IndexedFile & NTFS_MFT_MASK);
                        *FileAttributes = IndexEntry->FileName.FileAttributes;
                        NtfsReleaseAttributeContext(IndexAllocationCtx);
                        FrLdrTempFree(BitmapData, TAG_NTFS_BITMAP);
                        FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
                        FrLdrTempFree(MftRecord, TAG_NTFS_MFT);
                        return TRUE;
                    }
                    IndexEntry = (PNTFS_INDEX_ENTRY)((PCHAR)IndexEntry + IndexEntry->Length);
                }

                RecordOffset += IndexBlockSize;
            }

            NtfsReleaseAttributeContext(IndexAllocationCtx);
            FrLdrTempFree(BitmapData, TAG_NTFS_BITMAP);
        }

        FrLdrTempFree(IndexRecord, TAG_NTFS_INDEX_REC);
    }
    else
    {
        TRACE("Can't read MFT record\n");
    }
    FrLdrTempFree(MftRecord, TAG_NTFS_MFT);

    return FALSE;
}

static BOOLEAN NtfsLookupFile(PNTFS_VOLUME_INFO Volume, PCSTR FileName, PNTFS_MFT_RECORD MftRecord, PNTFS_FILE_HANDLE FileHandle)
{
    ULONG NumberOfPathParts;
    ULONG i;
    ULONGLONG CurrentMFTIndex;
    ULONG FileAttributes;
    CHAR PathPart[261];

    TRACE("NtfsLookupFile() FileName = %s\n", FileName);

    CurrentMFTIndex = NTFS_FILE_ROOT;

    /* Skip leading path separator, if any */
    if (*FileName == '\\' || *FileName == '/')
        ++FileName;
    PathPart[0] = ANSI_NULL;

    /* Figure out how many sub-directories we are nested in and loop once for each part */
    NumberOfPathParts = FsGetNumPathParts(FileName);
    for (i = 0; i < NumberOfPathParts; i++)
    {
        FsGetFirstNameFromPath(PathPart, FileName);

        for (; (*FileName != '\\') && (*FileName != '/') && (*FileName != '\0'); FileName++)
            ;
        FileName++;

        TRACE("- Lookup: %s\n", PathPart);
        if (!NtfsFindMftRecord(Volume, CurrentMFTIndex, PathPart, &CurrentMFTIndex, &FileAttributes))
        {
            TRACE("- Failed\n");
            return FALSE;
        }
        TRACE("- Lookup: %x\n", CurrentMFTIndex);
    }

    if (!NtfsReadMftRecord(Volume, CurrentMFTIndex, MftRecord))
    {
        TRACE("NtfsLookupFile: Can't read MFT record\n");
        return FALSE;
    }

    FileHandle->DataContext = NtfsFindAttribute(Volume, MftRecord, CurrentMFTIndex, NTFS_ATTR_TYPE_DATA, L"");
    if (FileHandle->DataContext == NULL)
    {
        TRACE("NtfsLookupFile: Can't find data attribute\n");
        return FALSE;
    }

    /* Map the attributes to ARC file attributes */
    FileHandle->Attributes = 0;
    if (FileAttributes & NTFS_FILE_ATTR_READONLY)
        FileHandle->Attributes |= ReadOnlyFile;
    if (FileAttributes & NTFS_FILE_ATTR_HIDDEN)
        FileHandle->Attributes |= HiddenFile;
    if (FileAttributes & NTFS_FILE_ATTR_SYSTEM)
        FileHandle->Attributes |= SystemFile;
    if (FileAttributes & NTFS_FILE_ATTR_ARCHIVE)
        FileHandle->Attributes |= ArchiveFile;
    if (FileAttributes & NTFS_FILE_ATTR_DIRECTORY)
        FileHandle->Attributes |= DirectoryFile;

    /* Copy the file name, perhaps truncated */
    FileHandle->FileNameLength = (ULONG)strlen(PathPart);
    FileHandle->FileNameLength = min(FileHandle->FileNameLength, sizeof(FileHandle->FileName) - 1);
    RtlCopyMemory(FileHandle->FileName, PathPart, FileHandle->FileNameLength);

    return TRUE;
}

ARC_STATUS NtfsClose(ULONG FileId)
{
    PNTFS_FILE_HANDLE FileHandle = FsGetDeviceSpecific(FileId);

    NtfsReleaseAttributeContext(FileHandle->DataContext);
    FrLdrTempFree(FileHandle, TAG_NTFS_FILE);

    return ESUCCESS;
}

ARC_STATUS NtfsGetFileInformation(ULONG FileId, FILEINFORMATION* Information)
{
    PNTFS_FILE_HANDLE FileHandle = FsGetDeviceSpecific(FileId);

    RtlZeroMemory(Information, sizeof(*Information));
    Information->EndingAddress.QuadPart = NtfsGetAttributeSize(&FileHandle->DataContext->Record);
    Information->CurrentAddress.QuadPart = FileHandle->Offset;

    /* Set the ARC file attributes */
    Information->Attributes = FileHandle->Attributes;

    /* Copy the file name, perhaps truncated, and NUL-terminated */
    Information->FileNameLength = min(FileHandle->FileNameLength, sizeof(Information->FileName) - 1);
    RtlCopyMemory(Information->FileName, FileHandle->FileName, Information->FileNameLength);
    Information->FileName[Information->FileNameLength] = ANSI_NULL;

    TRACE("NtfsGetFileInformation(%lu) -> FileSize = %llu, FilePointer = 0x%llx\n",
          FileId, Information->EndingAddress.QuadPart, Information->CurrentAddress.QuadPart);

    return ESUCCESS;
}

ARC_STATUS NtfsOpen(CHAR* Path, OPENMODE OpenMode, ULONG* FileId)
{
    PNTFS_VOLUME_INFO Volume;
    PNTFS_FILE_HANDLE FileHandle;
    PNTFS_MFT_RECORD MftRecord;
    ULONG DeviceId;

    //
    // Check parameters
    //
    if (OpenMode != OpenReadOnly)
        return EACCES;

    //
    // Get underlying device
    //
    DeviceId = FsGetDeviceId(*FileId);
    Volume = NtfsVolumes[DeviceId];

    TRACE("NtfsOpen() FileName = %s\n", Path);

    //
    // Allocate file structure
    //
    FileHandle = FrLdrTempAlloc(sizeof(NTFS_FILE_HANDLE) + Volume->MftRecordSize,
                                TAG_NTFS_FILE);
    if (!FileHandle)
    {
        return ENOMEM;
    }
    RtlZeroMemory(FileHandle, sizeof(NTFS_FILE_HANDLE) + Volume->MftRecordSize);
    FileHandle->Volume = Volume;

    //
    // Search file entry
    //
    MftRecord = (PNTFS_MFT_RECORD)(FileHandle + 1);
    if (!NtfsLookupFile(Volume, Path, MftRecord, FileHandle))
    {
        FrLdrTempFree(FileHandle, TAG_NTFS_FILE);
        return ENOENT;
    }

    FsSetDeviceSpecific(*FileId, FileHandle);
    return ESUCCESS;
}

ARC_STATUS NtfsRead(ULONG FileId, VOID* Buffer, ULONG N, ULONG* Count)
{
    PNTFS_FILE_HANDLE FileHandle = FsGetDeviceSpecific(FileId);
    ULONGLONG BytesRead64;

    /* Read data */
    BytesRead64 = NtfsReadAttribute(FileHandle->Volume, FileHandle->DataContext, FileHandle->Offset, Buffer, N);
    FileHandle->Offset += BytesRead64;
    *Count = (ULONG)BytesRead64;
    if (BytesRead64 > 0)
        return ESUCCESS;
    else
        return EIO;
}

ARC_STATUS NtfsSeek(ULONG FileId, LARGE_INTEGER* Position, SEEKMODE SeekMode)
{
    PNTFS_FILE_HANDLE FileHandle = FsGetDeviceSpecific(FileId);
    LARGE_INTEGER NewPosition = *Position;

    switch (SeekMode)
    {
        case SeekAbsolute:
            break;
        case SeekRelative:
            NewPosition.QuadPart += FileHandle->Offset;
            break;
        default:
            ASSERT(FALSE);
            return EINVAL;
    }

    if (NewPosition.QuadPart >= NtfsGetAttributeSize(&FileHandle->DataContext->Record))
        return EINVAL;

    FileHandle->Offset = NewPosition.QuadPart;
    return ESUCCESS;
}


/**
 * @brief
 * Returns the size of the NTFS volume laid on the storage media device
 * opened via @p DeviceId.
 **/
ULONGLONG
NtfsGetVolumeSize(
    _In_ ULONG DeviceId)
{
    PNTFS_VOLUME_INFO Volume = NtfsVolumes[DeviceId];
    ASSERT(Volume);
    return Volume->BootSector.VolumeSectorCount * Volume->BootSector.BytesPerSector;
}


const DEVVTBL NtfsFuncTable =
{
    NtfsClose,
    NtfsGetFileInformation,
    NtfsOpen,
    NtfsRead,
    NtfsSeek,
    L"ntfs",
};

const DEVVTBL* NtfsMount(ULONG DeviceId)
{
    PNTFS_VOLUME_INFO Volume;
    LARGE_INTEGER Position;
    ULONG Count;
    ARC_STATUS Status;

    TRACE("Enter NtfsMount(%lu)\n", DeviceId);

    //
    // Allocate data for volume information
    //
    Volume = FrLdrTempAlloc(sizeof(NTFS_VOLUME_INFO), TAG_NTFS_VOLUME);
    if (!Volume)
        return NULL;
    RtlZeroMemory(Volume, sizeof(NTFS_VOLUME_INFO));

    //
    // Read the BootSector
    //
    Position.QuadPart = 0;
    Status = ArcSeek(DeviceId, &Position, SeekAbsolute);
    if (Status != ESUCCESS)
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }
    Status = ArcRead(DeviceId, &Volume->BootSector, sizeof(Volume->BootSector), &Count);
    if (Status != ESUCCESS || Count != sizeof(Volume->BootSector))
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    //
    // Check if BootSector is valid. If no, return early
    //
    if (!RtlEqualMemory(Volume->BootSector.SystemId, "NTFS", 4))
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    /*
     * Validate geometry before using any BPB value in an allocation, shift,
     * division, or disk offset. Hibernation resume reads a large number of
     * extents from this volume, so malformed geometry must never reach the
     * resume image parser.
     */
    if (Volume->BootSector.BytesPerSector < 512 ||
        Volume->BootSector.BytesPerSector > 4096 ||
        (Volume->BootSector.BytesPerSector &
         (Volume->BootSector.BytesPerSector - 1)) != 0 ||
        Volume->BootSector.SectorsPerCluster == 0 ||
        (Volume->BootSector.SectorsPerCluster &
         (Volume->BootSector.SectorsPerCluster - 1)) != 0 ||
        Volume->BootSector.VolumeSectorCount == 0 ||
        Volume->BootSector.VolumeSectorCount /
            Volume->BootSector.SectorsPerCluster == 0 ||
        Volume->BootSector.MftLocation >=
            Volume->BootSector.VolumeSectorCount /
            Volume->BootSector.SectorsPerCluster ||
        Volume->BootSector.MftMirrorLocation >=
            Volume->BootSector.VolumeSectorCount /
            Volume->BootSector.SectorsPerCluster)
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    //
    // Calculate cluster size and MFT record size
    //
    Volume->ClusterSize = Volume->BootSector.SectorsPerCluster *
                          Volume->BootSector.BytesPerSector;
    if (Volume->ClusterSize > 65536)
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    if (Volume->BootSector.ClustersPerMftRecord > 0)
        Volume->MftRecordSize = Volume->BootSector.ClustersPerMftRecord * Volume->ClusterSize;
    else if (Volume->BootSector.ClustersPerMftRecord < 0 &&
             -(LONG)Volume->BootSector.ClustersPerMftRecord >= 9 &&
             -(LONG)Volume->BootSector.ClustersPerMftRecord <= 16)
        Volume->MftRecordSize = 1U << (-(LONG)Volume->BootSector.ClustersPerMftRecord);
    else
        Volume->MftRecordSize = 0;

    if (Volume->BootSector.ClustersPerIndexRecord > 0)
        Volume->IndexRecordSize = Volume->BootSector.ClustersPerIndexRecord * Volume->ClusterSize;
    else if (Volume->BootSector.ClustersPerIndexRecord < 0 &&
             -(LONG)Volume->BootSector.ClustersPerIndexRecord >= 9 &&
             -(LONG)Volume->BootSector.ClustersPerIndexRecord <= 16)
        Volume->IndexRecordSize = 1U << (-(LONG)Volume->BootSector.ClustersPerIndexRecord);
    else
        Volume->IndexRecordSize = 0;

    if (Volume->MftRecordSize < 512 || Volume->MftRecordSize > 65536 ||
        Volume->IndexRecordSize < 512 || Volume->IndexRecordSize > 65536)
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    TRACE("ClusterSize: 0x%x\n", Volume->ClusterSize);
    TRACE("ClustersPerMftRecord: %d\n", Volume->BootSector.ClustersPerMftRecord);
    TRACE("ClustersPerIndexRecord: %d\n", Volume->BootSector.ClustersPerIndexRecord);
    TRACE("MftRecordSize: 0x%x\n", Volume->MftRecordSize);
    TRACE("IndexRecordSize: 0x%x\n", Volume->IndexRecordSize);

    //
    // Read MFT index
    //
    TRACE("Reading MFT index...\n");
    Volume->MasterFileTable = FrLdrTempAlloc(Volume->MftRecordSize, TAG_NTFS_MFT);
    if (!Volume->MasterFileTable)
    {
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }
    Position.QuadPart = Volume->BootSector.MftLocation * Volume->ClusterSize;
    Status = ArcSeek(DeviceId, &Position, SeekAbsolute);
    if (Status != ESUCCESS)
    {
        FileSystemError("Failed to seek to Master File Table record.");
        FrLdrTempFree(Volume->MasterFileTable, TAG_NTFS_MFT);
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }
    Status = ArcRead(DeviceId, Volume->MasterFileTable, Volume->MftRecordSize, &Count);
    if (Status != ESUCCESS || Count != Volume->MftRecordSize)
    {
        FileSystemError("Failed to read the Master File Table record.");
        FrLdrTempFree(Volume->MasterFileTable, TAG_NTFS_MFT);
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    //
    // Keep room to read partial sectors
    //
    Volume->TemporarySector = FrLdrTempAlloc(Volume->BootSector.BytesPerSector, TAG_NTFS_DATA);
    if (!Volume->TemporarySector)
    {
        FileSystemError("Failed to allocate memory.");
        FrLdrTempFree(Volume->MasterFileTable, TAG_NTFS_MFT);
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    //
    // Keep device id
    //
    Volume->DeviceId = DeviceId;

    //
    // Search DATA attribute
    //
    TRACE("Searching for DATA attribute...\n");
    Volume->MFTContext = NtfsFindAttribute(Volume, Volume->MasterFileTable, 0, NTFS_ATTR_TYPE_DATA, L"");
    if (!Volume->MFTContext)
    {
        FileSystemError("Can't find data attribute for Master File Table.");
        FrLdrTempFree(Volume->MasterFileTable, TAG_NTFS_MFT);
        FrLdrTempFree(Volume, TAG_NTFS_VOLUME);
        return NULL;
    }

    //
    // Remember NTFS volume information
    //
    NtfsVolumes[DeviceId] = Volume;

    //
    // Return success
    //
    TRACE("NtfsMount(%lu) success\n", DeviceId);
    return &NtfsFuncTable;
}

#endif
