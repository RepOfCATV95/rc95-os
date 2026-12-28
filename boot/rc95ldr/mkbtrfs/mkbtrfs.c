/*
 *  PROJECT:     CATV 95 Btrfs Disk Utility
 *  LICENSE:     GPL-3.0-or-later
 *  FILE:        boot/rc95ldr/mkbtrfs/mkbtrfs.c
 *  PURPOSE:     mkbtrfs text UI (RC95LDR TextUI API) and BIOS application entry
 *  COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "mkbtrfs.h"
#include <string.h>

#include "rc95ldr_appsvc.h"

#define UI_TEXT_MAX 1024u

typedef struct _APP {
    const RC95MKBTRFS_PLATFORM *Platform;
    RC95MKBTRFS_DISK Disks[RC95MKBTRFS_MAX_DISKS];
    uint32_t DiskCount;
    uint32_t Current;
    uint8_t *FormatWorkspace;           /* RC95MKBTRFS_FORMAT_WORKSPACE(16K) */
    uint8_t *Scratch;                   /* RC95MKBTRFS_SCRATCH_SIZE */
    const uint8_t *Vbr;                 /* NULL when unavailable */
    const uint8_t *Mbr;
    uint64_t Entropy;
    char Text[UI_TEXT_MAX];
    size_t TextLength;
} APP;

/* ---- small text helpers ------------------------------------------------ */
static void
TextReset(APP *A)
{
    A->Text[0] = 0;
    A->TextLength = 0;
}

static void
TextAdd(APP *A, const char *S)
{
    size_t N = strlen(S);
    if (N > UI_TEXT_MAX - 1u - A->TextLength)
        N = UI_TEXT_MAX - 1u - A->TextLength;
    memcpy(A->Text + A->TextLength, S, N);
    A->TextLength += N;
    A->Text[A->TextLength] = 0;
}

static void
TextAddU64(APP *A, uint64_t V)
{
    char Buffer[24];
    Rc95MkBtrfsFormatU64(V, Buffer);
    TextAdd(A, Buffer);
}

static void
TextAddSize(APP *A, uint64_t Bytes)
{
    char Buffer[24];
    Rc95MkBtrfsFormatSize(Bytes, Buffer);
    TextAdd(A, Buffer);
}

static void
Say(const APP *A, const char *S)
{
    A->Platform->TextUi->Write(A->Platform->TextUi->Context, S);
}

static const char *
StatusName(RC95LDR_STATUS S)
{
    switch (S)
    {
        case Rc95LdrSuccess:          return "success";
        case Rc95LdrInvalidParameter: return "invalid parameter";
        case Rc95LdrUnsupported:      return "not supported here (GPT disk, read-only "
                                             "device or 4K-sector boot sector)";
        case Rc95LdrNotFound:         return "not found / no partition table / "
                                             "target is not Btrfs";
        case Rc95LdrBufferTooSmall:   return "too small or no free partition slot";
        case Rc95LdrCorruptData:      return "partition table is damaged "
                                             "(initialize the disk)";
        case Rc95LdrOutOfBounds:      return "range outside the disk";
        case Rc95LdrIoError:          return "disk I/O error";
        case Rc95LdrAlreadyExists:    return "overlaps an existing partition";
        default:                      return "failure";
    }
}

static uint32_t
WaitKey(APP *A)
{
    uint32_t Key = 0;
    if (A->Platform->TextUiExt->ReadKey(A->Platform->TextUiExt->Context,
                                        &Key) != Rc95LdrSuccess)
        Key = RC95LDR_TEXTUI_KEY_ESCAPE;
    A->Entropy = (A->Entropy * 6364136223846793005ull) + Key + 1442695040888963407ull;
    return Key;
}

static void
Pause(APP *A)
{
    Say(A, "\r\nPress any key to continue...");
    WaitKey(A);
}

static void
ShowFailure(APP *A, const char *Operation, RC95LDR_STATUS Status)
{
    TextReset(A);
    TextAdd(A, Operation);
    TextAdd(A, ": ");
    TextAdd(A, StatusName(Status));
    Rc95LdrTextUiShowError(A->Platform->TextUi, "mkbtrfs", A->Text, Status, 0,
                           "Press any key to continue");
    WaitKey(A);
}

static void
ShowMessage(APP *A, const char *Title, const char *Message)
{
    Rc95LdrTextUiClear(A->Platform->TextUi);
    Say(A, "\r\n  ");
    Say(A, Title);
    Say(A, "\r\n\r\n  ");
    Say(A, Message);
    Say(A, "\r\n");
    Pause(A);
}

/* Menu with a custom hint and an optional block of text printed below it.
 * Returns the selected index, or -1 when the user pressed ESC. */
static int
Menu(APP *A, const char *Title, const char *const *Items, size_t Count,
     size_t Initial, const char *Extra)
{
    size_t Sel = Initial < Count ? Initial : 0;
    for (;;)
    {
        uint32_t Key;
        Rc95LdrTextUiShowBootMenu(A->Platform->TextUi, Title, Items, Count, Sel,
                                  "UP/DOWN Select   ENTER Choose   ESC Back");
        if (Extra && *Extra)
        {
            Say(A, "\r\n");
            Say(A, Extra);
        }
        Key = WaitKey(A);
        if (Key == RC95LDR_TEXTUI_KEY_UP)
            Sel = Sel ? Sel - 1u : Count - 1u;
        else if (Key == RC95LDR_TEXTUI_KEY_DOWN)
            Sel = (Sel + 1u) % Count;
        else if (Key == RC95LDR_TEXTUI_KEY_ENTER)
            return (int)Sel;
        else if (Key == RC95LDR_TEXTUI_KEY_ESCAPE)
            return -1;
    }
}

static int
Confirm(APP *A, const char *Question)
{
    static const char *const Items[] = { "No, cancel", "Yes, continue" };
    return Menu(A, Question, Items, 2, 0, NULL) == 1;
}

/* Line editor on the stream console. Returns 1 on ENTER, 0 on ESC. */
static int
ReadLine(APP *A, const char *Prompt, char *Buffer, size_t Max, int DigitsOnly)
{
    size_t Length = strlen(Buffer);
    char Echo[2] = { 0, 0 };

    Say(A, Prompt);
    Say(A, Buffer);
    for (;;)
    {
        uint32_t Key = WaitKey(A);
        if (Key == RC95LDR_TEXTUI_KEY_ENTER || Key == '\r' || Key == '\n')
        {
            Say(A, "\r\n");
            return 1;
        }
        if (Key == RC95LDR_TEXTUI_KEY_ESCAPE)
            return 0;
        if (Key == 8u || Key == 127u)
        {
            if (Length)
            {
                Buffer[--Length] = 0;
                Say(A, "\b \b");
            }
        }
        else if (Key >= 0x20u && Key < 0x7Fu && Length < Max &&
                 (!DigitsOnly || (Key >= '0' && Key <= '9')) &&
                 (DigitsOnly || Key != '/'))
        {
            Buffer[Length++] = (char)Key;
            Buffer[Length] = 0;
            Echo[0] = (char)Key;
            Say(A, Echo);
        }
    }
}

static uint64_t
ParseU64(const char *S)
{
    uint64_t V = 0;
    while (*S >= '0' && *S <= '9')
        V = V * 10u + (uint64_t)(*S++ - '0');
    return V;
}

/* ---- disk layout text --------------------------------------------------- */
static void
DescribeDisk(APP *A, const RC95MKBTRFS_DISK *D)
{
    uint32_t I;

    TextReset(A);
    TextAdd(A, "  ");
    TextAdd(A, D->Name);
    TextAdd(A, "  ");
    TextAddSize(A, D->Device.BlockCount * D->Device.BlockSize);
    TextAdd(A, "  [");
    TextAdd(A, Rc95MkBtrfsSchemeName(D->Scheme));
    TextAdd(A, D->Damaged ? ", DAMAGED" : "");
    TextAdd(A, D->Device.Write ? "]\r\n" : ", read-only]\r\n");
    if (D->Scheme != Rc95MkBtrfsSchemeMbr)
        return;
    for (I = 0; I < RC95MKBTRFS_MBR_SLOTS; ++I)
    {
        const RC95MKBTRFS_PARTITION *P = &D->Partitions[I];
        TextAdd(A, "  ");
        TextAddU64(A, I + 1u);
        if (!P->Present)
        {
            TextAdd(A, "  (free slot)\r\n");
            continue;
        }
        TextAdd(A, P->Active ? "  * " : "    ");
        TextAdd(A, Rc95MkBtrfsFileSystemName(P->FileSystem));
        TextAdd(A, "  ");
        TextAdd(A, Rc95MkBtrfsPartitionTypeName(P->Type));
        TextAdd(A, "  ");
        TextAddSize(A, P->SectorCount * D->Device.BlockSize);
        TextAdd(A, "  @LBA ");
        TextAddU64(A, P->StartLba);
        TextAdd(A, "\r\n");
    }
}

static RC95MKBTRFS_DISK *
CurrentDisk(APP *A)
{
    return &A->Disks[A->Current];
}

/* The VBR code addresses the disk in 512-byte units. */
static int
CanWriteVbr(APP *A)
{
    return A->Vbr && CurrentDisk(A)->Device.BlockSize == 512u;
}

static int
SelectPartition(APP *A, const char *Title, int NeedBtrfs)
{
    const RC95MKBTRFS_DISK *D = CurrentDisk(A);
    static char Labels[RC95MKBTRFS_MBR_SLOTS][64];
    const char *Items[RC95MKBTRFS_MBR_SLOTS];
    uint32_t Map[RC95MKBTRFS_MBR_SLOTS], N = 0, I;
    int Choice;

    if (D->Scheme != Rc95MkBtrfsSchemeMbr || D->Damaged)
    {
        ShowMessage(A, Title, D->Scheme == Rc95MkBtrfsSchemeGpt ?
            "GPT disks are not edited by mkbtrfs. Initialize the disk first." :
            "The disk has no usable MBR partition table.");
        return -1;
    }
    for (I = 0; I < RC95MKBTRFS_MBR_SLOTS; ++I)
    {
        const RC95MKBTRFS_PARTITION *P = &D->Partitions[I];
        if (!P->Present || P->FileSystem == Rc95MkBtrfsFsExtended ||
            (NeedBtrfs && P->FileSystem != Rc95MkBtrfsFsBtrfs))
            continue;
        TextReset(A);
        TextAddU64(A, I + 1u);
        TextAdd(A, ": ");
        TextAddSize(A, P->SectorCount * D->Device.BlockSize);
        TextAdd(A, " ");
        TextAdd(A, Rc95MkBtrfsFileSystemName(P->FileSystem));
        strncpy(Labels[N], A->Text, sizeof(Labels[N]) - 1u);
        Labels[N][sizeof(Labels[N]) - 1u] = 0;
        Items[N] = Labels[N];
        Map[N++] = I;
    }
    if (!N)
    {
        ShowMessage(A, Title, NeedBtrfs ?
            "No Btrfs partition on this disk. Format one first." :
            "There is no partition to select.");
        return -1;
    }
    Choice = Menu(A, Title, Items, N, 0, NULL);
    return Choice < 0 ? -1 : (int)Map[Choice];
}

/* ---- operations --------------------------------------------------------- */
static void
Refresh(APP *A)
{
    RC95LDR_STATUS S = Rc95MkBtrfsRefreshDisk(CurrentDisk(A), A->Scratch,
                                              RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
        ShowFailure(A, "Rereading the disk", S);
}

static int
DoInitialize(APP *A)
{
    RC95LDR_STATUS S;
    if (!Confirm(A, "Erase the partition table of this disk?"))
        return 0;
    S = Rc95MkBtrfsInitializeMbr(CurrentDisk(A), A->Mbr, A->Entropy,
                                 A->Scratch, RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Initialize disk", S);
        return 0;
    }
    return 1;
}

static int
DoCreate(APP *A, int Interactive)
{
    RC95MKBTRFS_DISK *D = CurrentDisk(A);
    uint64_t FreeStart, FreeCount, Sectors = 0;
    char Size[12] = "";
    RC95LDR_STATUS S;
    uint32_t Slot;

    S = Rc95MkBtrfsFindFreeRange(D, 1, &FreeStart, &FreeCount);
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Create partition", S);
        return 0;
    }
    if (Interactive)
    {
        uint64_t FreeBytes = FreeCount * D->Device.BlockSize;
        Rc95LdrTextUiClear(A->Platform->TextUi);
        Say(A, "\r\n  Create Btrfs partition\r\n\r\n  Largest free space: ");
        TextReset(A);
        TextAddSize(A, FreeBytes);
        Say(A, A->Text);
        Say(A, "\r\n  Size in MiB (empty = all, ESC = cancel).\r\n\r\n");
        if (!ReadLine(A, "  Size (MiB): ", Size, 10, 1))
            return 0;
        if (Size[0])
        {
            uint64_t Bytes = ParseU64(Size) * 1024ull * 1024ull;
            Sectors = Bytes / D->Device.BlockSize;
            if (!Sectors || Sectors > FreeCount)
            {
                ShowFailure(A, "Create partition", Rc95LdrOutOfBounds);
                return 0;
            }
        }
    }
    S = Rc95MkBtrfsCreatePartition(D, FreeStart, Sectors, RC95MKBTRFS_MBR_TYPE_BTRFS,
                                   1, &Slot, A->Scratch,
                                   RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Create partition", S);
        return 0;
    }
    return (int)Slot + 1;
}

static int
DoDelete(APP *A)
{
    int Slot = SelectPartition(A, "Delete which partition?", 0);
    RC95LDR_STATUS S;
    if (Slot < 0 || !Confirm(A, "Delete it and erase its filesystem?"))
        return 0;
    S = Rc95MkBtrfsDeletePartition(CurrentDisk(A), (uint32_t)Slot, 1,
                                   A->Scratch, RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Delete partition", S);
        return 0;
    }
    return 1;
}

static void
Progress(void *Context, const char *Operation, uint32_t Percent)
{
    APP *A = (APP *)Context;
    if (Percent == 0)
        Rc95LdrTextUiShowProgress(A->Platform->TextUi, Operation);
    Rc95LdrTextUiUpdateProgress(A->Platform->TextUi, Operation, Percent);
}

static int
FormatSlot(APP *A, uint32_t Slot, uint32_t NodeSize, const char *Label)
{
    RC95MKBTRFS_DISK *D = CurrentDisk(A);
    RC95MKBTRFS_PARTITION P = D->Partitions[Slot];
    RC95MKBTRFS_FORMAT_OPTIONS O;
    RC95MKBTRFS_FORMAT_RESULT R;
    RC95LDR_STATUS S;

    memset(&O, 0, sizeof(O));
    O.StructureSize = sizeof(O);
    O.NodeSize = NodeSize;
    O.Label = Label;
    O.Entropy = A->Entropy ^ ((uint64_t)D->Signature << 32);
    O.UnixTime = A->Platform->GetUnixTime ?
        A->Platform->GetUnixTime(A->Platform->Context) : 0;
    O.Progress = Progress;
    O.ProgressContext = A;
    S = Rc95MkBtrfsFormat(&D->Device, P.StartLba, P.SectorCount, &O,
                          A->FormatWorkspace,
                          RC95MKBTRFS_FORMAT_WORKSPACE(RC95MKBTRFS_NODE_SIZE_BOOT_MAX),
                          &R);
    if (S == Rc95LdrSuccess)
    {
        Progress(A, "Verifying...", 95);
        S = Rc95MkBtrfsVerify(&D->Device, P.StartLba, P.SectorCount,
                              A->FormatWorkspace,
                              RC95MKBTRFS_FORMAT_WORKSPACE(RC95MKBTRFS_NODE_SIZE_BOOT_MAX));
    }
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Format", S);
        return 0;
    }
    return 1;
}

static int
ChooseNodeSize(APP *A, uint32_t *NodeSize)
{
    static const char *const Items[] = { "16 KiB nodes (default)", "8 KiB nodes",
                                         "4 KiB nodes" };
    int C = Menu(A, "Btrfs metadata node size", Items, 3, 0, NULL);
    if (C < 0)
        return 0;
    *NodeSize = C == 0 ? 16384u : (C == 1 ? 8192u : 4096u);
    return 1;
}

static int
WriteBootSector(APP *A, uint32_t Slot, int Interactive)
{
    RC95MKBTRFS_DISK *D = CurrentDisk(A);
    const RC95MKBTRFS_PARTITION *P = &D->Partitions[Slot];
    RC95LDR_STATUS S;

    if (!A->Vbr)
    {
        if (Interactive)
            ShowMessage(A, "Write boot sector",
                "This build of mkbtrfs has no Btrfs boot sector image "
                "(BIOS boot sector binaries were not available).");
        return 0;
    }
    S = Rc95MkBtrfsWriteVbr(&D->Device, P->StartLba, P->SectorCount, A->Vbr,
                            RC95MKBTRFS_VBR_SIZE, A->Scratch,
                            RC95MKBTRFS_SCRATCH_SIZE);
    if (S == Rc95LdrSuccess)
        S = Rc95MkBtrfsSetActivePartition(D, Slot, A->Scratch,
                                          RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Write boot sector", S);
        return 0;
    }
    return 1;
}

static void
DoFormat(APP *A)
{
    int Slot = SelectPartition(A, "Format which partition as Btrfs?", 0);
    uint32_t NodeSize;
    char Label[RC95MKBTRFS_LABEL_MAX + 1u] = "RC95";
    const RC95MKBTRFS_PARTITION *P;

    if (Slot < 0 || !ChooseNodeSize(A, &NodeSize))
        return;
    P = &CurrentDisk(A)->Partitions[Slot];
    if (P->SectorCount * CurrentDisk(A)->Device.BlockSize < RC95MKBTRFS_MIN_VOLUME_BYTES)
    {
        ShowFailure(A, "Format", Rc95LdrBufferTooSmall);
        return;
    }
    Rc95LdrTextUiClear(A->Platform->TextUi);
    Say(A, "\r\n  Volume label (max 32 chars, ESC = cancel)\r\n\r\n");
    if (!ReadLine(A, "  Label: ", Label, 32, 0))
        return;
    if (!Confirm(A, "ALL DATA on the partition will be LOST. Format?"))
        return;
    if (!FormatSlot(A, (uint32_t)Slot, NodeSize, Label))
        return;
    Refresh(A);
    if (CanWriteVbr(A) && Confirm(A, "Write the Btrfs boot sector and set active?"))
    {
        if (WriteBootSector(A, (uint32_t)Slot, 1))
            Refresh(A);
    }
    ShowMessage(A, "Format complete",
        "Empty Btrfs created. Copy VENEER.EXE and RC95LDR.SYS to its root "
        "to make it bootable.");
}

static void
DoWriteVbr(APP *A)
{
    int Slot = SelectPartition(A, "Write boot sector to which partition?", 1);
    if (Slot < 0)
        return;
    if (!Confirm(A, "Overwrite the first 6 KiB of the partition?"))
        return;
    if (WriteBootSector(A, (uint32_t)Slot, 1))
    {
        Refresh(A);
        ShowMessage(A, "Boot sector", "Btrfs boot sector written; partition set active.");
    }
}

static void
DoWriteMbr(APP *A)
{
    RC95LDR_STATUS S;
    if (!A->Mbr)
    {
        ShowMessage(A, "MBR boot code", "No MBR boot code image in this build.");
        return;
    }
    if (!Confirm(A, "Replace the MBR boot code (table is kept)?"))
        return;
    S = Rc95MkBtrfsWriteMbrBootCode(CurrentDisk(A), A->Mbr, RC95MKBTRFS_MBR_SIZE,
                                    A->Scratch, RC95MKBTRFS_SCRATCH_SIZE);
    if (S != Rc95LdrSuccess)
        ShowFailure(A, "Write MBR boot code", S);
    else
        ShowMessage(A, "MBR boot code", "Boot code written.");
}

/* Reject, before anything is erased, a disk the wizard could not finish. */
static RC95LDR_STATUS
CheckWizardDisk(const RC95MKBTRFS_DISK *D)
{
    uint64_t Align = Rc95MkBtrfsAlignBlocks(&D->Device);
    uint64_t Limit = D->Device.BlockCount;

    if (!D->Device.Write)
        return Rc95LdrUnsupported;
    if (!Align)
        return Rc95LdrInvalidParameter;
    if (Limit > RC95MKBTRFS_MBR_MAX_LBA)
        Limit = RC95MKBTRFS_MBR_MAX_LBA;
    Limit = Limit / Align * Align;
    /* The first aligned MiB stays outside the partition. */
    if (Limit <= Align ||
        (Limit - Align) * D->Device.BlockSize < RC95MKBTRFS_MIN_VOLUME_BYTES)
        return Rc95LdrBufferTooSmall;
    return Rc95LdrSuccess;
}

/* One-shot: new MBR, one Btrfs partition over the whole disk, format, boot. */
static void
DoWizard(APP *A)
{
    uint32_t NodeSize;
    uint32_t Slot;
    int Created, Bootable;
    RC95LDR_STATUS S = CheckWizardDisk(CurrentDisk(A));

    if (S != Rc95LdrSuccess)
    {
        ShowFailure(A, "Create Btrfs boot disk (nothing was changed)", S);
        return;
    }
    Bootable = A->Mbr && CanWriteVbr(A);
    if (!Bootable &&
        !Confirm(A, "This disk will NOT boot (no boot images or not 512-byte "
                    "sectors). Continue?"))
        return;
    if (!ChooseNodeSize(A, &NodeSize))
        return;
    if (!Confirm(A, "THIS ERASES THE ENTIRE DISK. Create Btrfs boot disk?"))
        return;
    if (!DoInitialize(A))
        return;
    Created = DoCreate(A, 0);
    if (!Created)
        return;
    Slot = (uint32_t)Created - 1u;
    if (!FormatSlot(A, Slot, NodeSize, "RC95"))
        return;
    Refresh(A);
    if (CanWriteVbr(A) && !WriteBootSector(A, Slot, 0))
        return;
    Refresh(A);
    ShowMessage(A, "Btrfs disk ready", Bootable ?
        "Partition table, Btrfs and boot sector written. Copy VENEER.EXE and "
        "RC95LDR.SYS to the root of the new volume." :
        "Partition table and Btrfs written. This disk is not bootable.");
}

static void
DoSelectDisk(APP *A)
{
    static char Labels[RC95LDR_TEXTUI_MAX_MENU_ITEMS][48];
    const char *Items[RC95LDR_TEXTUI_MAX_MENU_ITEMS];
    /* The boot menu rejects long lists, so page when there are more disks
     * than it holds; the last row then leads to the next page. */
    uint32_t Page = A->DiskCount > RC95LDR_TEXTUI_MAX_MENU_ITEMS ?
        RC95LDR_TEXTUI_MAX_MENU_ITEMS - 1u : A->DiskCount;
    uint32_t First = A->Current / Page * Page;

    for (;;)
    {
        uint32_t I, Count, N = 0;
        int C;

        Count = A->DiskCount - First < Page ? A->DiskCount - First : Page;
        for (I = 0; I < Count; ++I, ++N)
        {
            const RC95MKBTRFS_DISK *D = &A->Disks[First + I];
            TextReset(A);
            TextAdd(A, D->Name);
            TextAdd(A, "  ");
            TextAddSize(A, D->Device.BlockCount * D->Device.BlockSize);
            strncpy(Labels[N], A->Text, sizeof(Labels[N]) - 1u);
            Labels[N][sizeof(Labels[N]) - 1u] = 0;
            Items[N] = Labels[N];
        }
        if (A->DiskCount > Page)
            Items[N++] = "More disks...";
        C = Menu(A, "Select disk", Items, N,
                 A->Current >= First && A->Current - First < Count ?
                     A->Current - First : 0, NULL);
        if (C < 0)
            return;
        if ((uint32_t)C < Count)
        {
            A->Current = First + (uint32_t)C;
            return;
        }
        First = First + Page < A->DiskCount ? First + Page : 0;
    }
}

static RC95LDR_STATUS
LoadDisks(APP *A)
{
    const RC95MKBTRFS_PLATFORM *P = A->Platform;
    uint32_t Count = 0, I;
    RC95LDR_STATUS S = P->GetDiskCount(P->Context, &Count);

    if (S != Rc95LdrSuccess)
        return S;
    for (I = 0; I < Count && A->DiskCount < RC95MKBTRFS_MAX_DISKS; ++I)
    {
        RC95LDR_BLOCK_DEVICE Device;
        char Name[RC95MKBTRFS_NAME_MAX];
        memset(&Device, 0, sizeof(Device));
        memset(Name, 0, sizeof(Name));
        if (P->OpenDisk(P->Context, I, &Device, Name) != Rc95LdrSuccess)
            continue;
        if (Rc95MkBtrfsOpenDisk(&Device, I, Name, A->Scratch,
                                RC95MKBTRFS_SCRATCH_SIZE,
                                &A->Disks[A->DiskCount]) == Rc95LdrSuccess)
            ++A->DiskCount;
    }
    return A->DiskCount ? Rc95LdrSuccess : Rc95LdrNotFound;
}

RC95LDR_STATUS
Rc95MkBtrfsRun(const RC95MKBTRFS_PLATFORM *Platform)
{
    static const char *const Items[] = {
        "Select disk",
        "Create Btrfs boot disk (wizard: erase disk, partition, format, boot)",
        "Initialize disk (new empty MBR partition table)",
        "Create Btrfs partition",
        "Delete partition",
        "Format partition as Btrfs",
        "Write Btrfs boot sector (VBR) and set active",
        "Write MBR boot code",
        "Rescan disk",
        "Exit"
    };
    static APP A;
    RC95LDR_STATUS Status;
    int Choice, Last = 0;

    if (!Platform || Platform->StructureSize < sizeof(*Platform) ||
        Platform->Version != RC95MKBTRFS_PLATFORM_VERSION ||
        !Platform->TextUi || !Platform->TextUi->Write ||
        !Platform->TextUi->Clear || !Platform->TextUiExt ||
        !Platform->TextUiExt->ReadKey || !Platform->GetDiskCount ||
        !Platform->OpenDisk || !Platform->Workspace ||
        Platform->WorkspaceLength < RC95MKBTRFS_APP_WORKSPACE)
        return Rc95LdrInvalidParameter;

    memset(&A, 0, sizeof(A));
    A.Platform = Platform;
    A.FormatWorkspace = Platform->Workspace;
    A.Scratch = Platform->Workspace +
        RC95MKBTRFS_FORMAT_WORKSPACE(RC95MKBTRFS_NODE_SIZE_BOOT_MAX);
    A.Entropy = Platform->GetEntropy ? Platform->GetEntropy(Platform->Context) : 0;

    if (Platform->VbrImage)
        A.Vbr = Platform->VbrImageLength == RC95MKBTRFS_VBR_SIZE ?
                Platform->VbrImage : NULL;
    else if (Rc95MkBtrfsEmbeddedVbrLength == RC95MKBTRFS_VBR_SIZE)
        A.Vbr = Rc95MkBtrfsEmbeddedVbr;
    if (Platform->MbrImage)
        A.Mbr = Platform->MbrImageLength == RC95MKBTRFS_MBR_SIZE ?
                Platform->MbrImage : NULL;
    else if (Rc95MkBtrfsEmbeddedMbrLength == RC95MKBTRFS_MBR_SIZE)
        A.Mbr = Rc95MkBtrfsEmbeddedMbr;

    Status = LoadDisks(&A);
    if (Status != Rc95LdrSuccess)
    {
        ShowMessage(&A, "mkbtrfs", "No usable disks were found.");
        return Status;
    }

    for (;;)
    {
        DescribeDisk(&A, CurrentDisk(&A));
        Choice = Menu(&A, "RC95LDR Btrfs Disk Utility (mkbtrfs)", Items,
                      sizeof(Items) / sizeof(Items[0]), (size_t)Last, A.Text);
        if (Choice < 0 || Choice == 9)
            return Rc95LdrSuccess;
        Last = Choice;
        switch (Choice)
        {
            case 0: DoSelectDisk(&A); break;
            case 1: DoWizard(&A); break;
            case 2: if (DoInitialize(&A)) ShowMessage(&A, "Initialize", "New empty MBR written."); break;
            case 3: if (DoCreate(&A, 1)) ShowMessage(&A, "Create partition", "Partition created and marked active."); break;
            case 4: if (DoDelete(&A)) ShowMessage(&A, "Delete partition", "Partition deleted."); break;
            case 5: DoFormat(&A); break;
            case 6: DoWriteVbr(&A); break;
            case 7: DoWriteMbr(&A); break;
            case 8: Refresh(&A); break;
            default: break;
        }
    }
}

/* ---- RC95LDR application-services entry ------------------------------- */

typedef struct _APP_DEVICE_CONTEXT {
    const RC95LDR_APP_SERVICES *Services;
    uint32_t Index;
} APP_DEVICE_CONTEXT;

typedef struct _APP_SERVICE_PLATFORM {
    const RC95LDR_APP_SERVICES *Services;
    APP_DEVICE_CONTEXT Devices[RC95MKBTRFS_MAX_DISKS];
    uint32_t DeviceCount;
    RC95LDR_TEXTUI TextUi;
    RC95LDR_TEXTUI_EXT TextUiExt;
    RC95MKBTRFS_PLATFORM Platform;
    uint8_t Workspace[RC95MKBTRFS_APP_WORKSPACE];
} APP_SERVICE_PLATFORM;

static APP_SERVICE_PLATFORM AppServicePlatform;

static RC95LDR_STATUS
AppWrite(void *Context, const char *Text)
{
    const RC95LDR_APP_SERVICES *S =
        (const RC95LDR_APP_SERVICES *)Context;
    return (!S || !Text) ? Rc95LdrInvalidParameter :
        S->WriteConsole(S->Context, Text);
}

static RC95LDR_STATUS
AppClear(void *Context)
{
    /* The stable application ABI intentionally exposes a stream console,
       not a firmware-specific screen-clear primitive. Keep this portable. */
    return AppWrite(Context, "\r\n\r\n");
}

static RC95LDR_STATUS
AppReadKey(void *Context, uint32_t *Key)
{
    const RC95LDR_APP_SERVICES *S =
        (const RC95LDR_APP_SERVICES *)Context;
    return (!S || !Key) ? Rc95LdrInvalidParameter :
        S->ReadKey(S->Context, Key);
}

static RC95LDR_STATUS
AppReadBlocks(void *Context, uint64_t Lba, uint32_t Count,
              void *Buffer, size_t Length)
{
    APP_DEVICE_CONTEXT *D = (APP_DEVICE_CONTEXT *)Context;
    return (!D || !D->Services) ? Rc95LdrInvalidParameter :
        Rc95LdrAppReadBlocks(D->Services, D->Index, Lba, Count,
                             Buffer, Length);
}

static RC95LDR_STATUS
AppWriteBlocks(void *Context, uint64_t Lba, uint32_t Count,
               const void *Buffer, size_t Length)
{
    APP_DEVICE_CONTEXT *D = (APP_DEVICE_CONTEXT *)Context;
    return (!D || !D->Services) ? Rc95LdrInvalidParameter :
        Rc95LdrAppWriteBlocks(D->Services, D->Index, Lba, Count,
                              Buffer, Length);
}

static RC95LDR_STATUS
AppFlushBlocks(void *Context)
{
    APP_DEVICE_CONTEXT *D = (APP_DEVICE_CONTEXT *)Context;
    return (!D || !D->Services) ? Rc95LdrInvalidParameter :
        Rc95LdrAppFlushBlocks(D->Services, D->Index);
}

static RC95LDR_STATUS
AppGetDiskCount(void *Context, uint32_t *Count)
{
    APP_SERVICE_PLATFORM *P = (APP_SERVICE_PLATFORM *)Context;
    uint32_t Available = 0;
    RC95LDR_STATUS Status;
    if (!P || !Count) return Rc95LdrInvalidParameter;
    Status = P->Services->GetBlockDeviceCount(P->Services->Context, &Available);
    if (Status != Rc95LdrSuccess) return Status;
    P->DeviceCount = Available < RC95MKBTRFS_MAX_DISKS
        ? Available : RC95MKBTRFS_MAX_DISKS;
    *Count = P->DeviceCount;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
AppOpenDisk(void *Context, uint32_t Index, RC95LDR_BLOCK_DEVICE *Device,
            char Name[RC95MKBTRFS_NAME_MAX])
{
    APP_SERVICE_PLATFORM *P = (APP_SERVICE_PLATFORM *)Context;
    RC95LDR_APP_BLOCK_DEVICE_INFO Info;
    APP_DEVICE_CONTEXT *D;
    RC95LDR_STATUS Status;
    static const char Digits[] = "0123456789ABCDEF";

    if (!P || !Device || !Name || Index >= P->DeviceCount)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrAppGetBlockDeviceInfo(P->Services, Index, &Info);
    if (Status != Rc95LdrSuccess) return Status;

    D = &P->Devices[Index];
    D->Services = P->Services;
    D->Index = Index;
    memset(Device, 0, sizeof(*Device));
    Device->DeviceContext = D;
    Device->BlockCount = Info.BlockCount;
    Device->BlockSize = Info.BlockSize;
    Device->Read = AppReadBlocks;
    if (Info.Flags & RC95LDR_APP_DEVICE_WRITABLE)
        Device->Write = AppWriteBlocks;
    if (P->Services->Capabilities & RC95LDR_APP_CAP_BLOCK_FLUSH)
        Device->Flush = AppFlushBlocks;

    memcpy(Name, "Disk 00 (RC95LDR)", 18);
    Name[5] = Digits[(Index >> 4) & 15u];
    Name[6] = Digits[Index & 15u];
    return Rc95LdrSuccess;
}

static uint64_t
AppEntropy(void *Context)
{
    APP_SERVICE_PLATFORM *P = (APP_SERVICE_PLATFORM *)Context;
    uint64_t Value = 0x243F6A8885A308D3ull;
    uint32_t I;
    for (I = 0; I < P->DeviceCount; ++I)
    {
        RC95LDR_APP_BLOCK_DEVICE_INFO Info;
        if (Rc95LdrAppGetBlockDeviceInfo(P->Services, I, &Info) ==
            Rc95LdrSuccess)
            Value = (Value ^ Info.DeviceId ^ Info.BlockCount) *
                0x100000001B3ull;
    }
    return Value;
}

RC95LDR_STATUS
Rc95MkBtrfsAppMain(const RC95LDR_APP_SERVICES *Services)
{
    APP_SERVICE_PLATFORM *P = &AppServicePlatform;
    RC95LDR_STATUS Status;

    if (!Services)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrValidateAppServices(Services, Services->StructureSize,
        Services->Firmware, Services->Architecture);
    if (Status != Rc95LdrSuccess)
        return Status;

    memset(P, 0, sizeof(*P));
    P->Services = Services;

    P->TextUi.StructureSize = sizeof(P->TextUi);
    P->TextUi.Version = RC95LDR_TEXTUI_VERSION;
    P->TextUi.Context = (void *)Services;
    P->TextUi.Write = AppWrite;
    P->TextUi.Clear = AppClear;

    P->TextUiExt.StructureSize = sizeof(P->TextUiExt);
    P->TextUiExt.Version = RC95LDR_TEXTUI_EXT_VERSION;
    P->TextUiExt.Context = (void *)Services;
    P->TextUiExt.ReadKey = AppReadKey;

    P->Platform.StructureSize = sizeof(P->Platform);
    P->Platform.Version = RC95MKBTRFS_PLATFORM_VERSION;
    P->Platform.Context = P;
    P->Platform.TextUi = &P->TextUi;
    P->Platform.TextUiExt = &P->TextUiExt;
    P->Platform.GetDiskCount = AppGetDiskCount;
    P->Platform.OpenDisk = AppOpenDisk;
    P->Platform.GetEntropy = AppEntropy;
    P->Platform.Workspace = P->Workspace;
    P->Platform.WorkspaceLength = sizeof(P->Workspace);
    return Rc95MkBtrfsRun(&P->Platform);
}


/* PE entry point used by RC95LDR application launches on BIOS and UEFI. */
RC95LDR_STATUS RC95LDR_MODULE_ABI
Rc95MkBtrfsModuleEntry(const RC95LDR_MODULE_HANDOFF *Handoff)
{
    const RC95LDR_MODULE_HANDOFF_V2 *HandoffV2 =
        (const RC95LDR_MODULE_HANDOFF_V2 *)Handoff;
    RC95LDR_STATUS Status;

    if (!Handoff)
        return Rc95LdrInvalidParameter;
    Status = Rc95LdrValidateModuleHandoffV2(HandoffV2,
        Handoff->StructureSize, Rc95LdrModuleApplication,
        Handoff->Firmware, Handoff->Architecture);
    if (Status != Rc95LdrSuccess)
        return Status;

    return Rc95MkBtrfsAppMain(
        (const RC95LDR_APP_SERVICES *)(uintptr_t)
            HandoffV2->ApplicationServices);
}
