#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <typedefs.h>
#include <pecoff.h>

static
void
Usage(void)
{
    printf("Converts a coff object file into a raw binary file.\n"
           "Syntax: obj2bin <source file> <dest file> <base address>\n");
}

static
unsigned int
GetSectionAlignment(DWORD Characteristics)
{
    unsigned int AlignmentCode;

    AlignmentCode = (Characteristics & IMAGE_SCN_ALIGN_MASK) >> 20;
    if (AlignmentCode == 0)
        return 1;

    return 1u << (AlignmentCode - 1);
}

static
int
AlignOutputAddress(unsigned int Address,
                   unsigned int Alignment,
                   unsigned int *AlignedAddress)
{
    unsigned int Mask;

    Mask = Alignment - 1;
    if (Address > 0xffffffffu - Mask)
        return 0;

    *AlignedAddress = (Address + Mask) & ~Mask;
    return 1;
}

static
int
RelocateSection(
    char *pData,
    IMAGE_SECTION_HEADER *pSectionHeader,
    PIMAGE_SYMBOL pSymbols,
    const unsigned int *pSectionOffsets,
    const unsigned char *pSectionIncluded,
    unsigned short nSectionCount,
    unsigned int nBaseAddress,
    unsigned int nOutputSectionAddress)
{
    unsigned int i, nOffset, nRelocationBase, nRelocationAddress;
    PIMAGE_RELOCATION pReloc;
    PIMAGE_SYMBOL pSymbol;
    char *pSection;
    WORD *p16;
    DWORD *p32;

    pSection = pData + pSectionHeader->PointerToRawData;
    pReloc = (PIMAGE_RELOCATION)(pData + pSectionHeader->PointerToRelocations);

    for (i = 0; i < pSectionHeader->NumberOfRelocations; i++)
    {
        nOffset = pReloc->VirtualAddress - pSectionHeader->VirtualAddress;
        pSymbol = &pSymbols[pReloc->SymbolTableIndex];

        if (pReloc->Type == IMAGE_REL_I386_ABSOLUTE)
        {
            pReloc++;
            continue;
        }

        if (pSymbol->SectionNumber > 0 &&
            pSymbol->SectionNumber <= (SHORT)nSectionCount &&
            pSectionIncluded[pSymbol->SectionNumber])
        {
            nRelocationBase = pSectionOffsets[pSymbol->SectionNumber];
        }
        else if (pSymbol->SectionNumber == -1)
        {
            nRelocationBase = 0;
        }
        else
        {
            fprintf(stderr, "Unresolved or omitted COFF symbol section %d\n",
                    pSymbol->SectionNumber);
            return 0;
        }

        nRelocationAddress = nOutputSectionAddress + nOffset;

        switch (pReloc->Type)
        {
            case IMAGE_REL_I386_DIR16:
                if (nOffset > pSectionHeader->SizeOfRawData ||
                    sizeof(WORD) > pSectionHeader->SizeOfRawData - nOffset)
                    return 0;
                p16 = (void*)(pSection + nOffset);
                *p16 = (WORD)(*p16 + pSymbol->Value + nRelocationBase);
                break;

            /* GNU i386 COFF R_PCRWORD (16-bit PC-relative displacement). */
            case 0x0010:
            case IMAGE_REL_I386_REL16:
                if (nOffset > pSectionHeader->SizeOfRawData ||
                    sizeof(WORD) > pSectionHeader->SizeOfRawData - nOffset)
                    return 0;
                p16 = (void*)(pSection + nOffset);
                *p16 = (WORD)(*p16 + pSymbol->Value + nRelocationBase -
                              nRelocationAddress);
                break;

            case IMAGE_REL_I386_DIR32:
                if (nOffset > pSectionHeader->SizeOfRawData ||
                    sizeof(DWORD) > pSectionHeader->SizeOfRawData - nOffset)
                    return 0;
                p32 = (void*)(pSection + nOffset);
                *p32 += pSymbol->Value + nRelocationBase;
                break;

            case IMAGE_REL_I386_DIR32NB:
                if (nOffset > pSectionHeader->SizeOfRawData ||
                    sizeof(DWORD) > pSectionHeader->SizeOfRawData - nOffset)
                    return 0;
                p32 = (void*)(pSection + nOffset);
                *p32 += pSymbol->Value + nRelocationBase - nBaseAddress;
                break;

            case IMAGE_REL_I386_REL32:
                if (nOffset > pSectionHeader->SizeOfRawData ||
                    sizeof(DWORD) > pSectionHeader->SizeOfRawData - nOffset)
                    return 0;
                p32 = (void*)(pSection + nOffset);
                *p32 += pSymbol->Value + nRelocationBase -
                        nRelocationAddress;
                break;

            default:
                fprintf(stderr, "Unknown relocation type %u, address 0x%x\n",
                        pReloc->Type, (unsigned)pReloc->VirtualAddress);
                return 0;
        }

        pReloc++;
    }

    return 1;
}

int main(int argc, char *argv[])
{
    char *pszSourceFile;
    char *pszDestFile;
    unsigned long nFileSize, nBaseAddress;
    FILE *pSourceFile, *pDestFile;
    IMAGE_FILE_HEADER *pFileHeader;
    IMAGE_SECTION_HEADER *pSectionHeader;
    unsigned int i;
    char *pData;
    PIMAGE_SYMBOL pSymbols;
    unsigned int *pSectionOffsets;
    unsigned char *pSectionIncluded;
    unsigned long nOutputAddress;
    unsigned int nAlignedAddress, nCurrentOutputAddress, nPadding;
    static const unsigned char ZeroPadding[8192] = { 0 };

    if ((argc != 4) || (strcmp(argv[1], "--help") == 0))
    {
        Usage();
        return -1;
    }

    pszSourceFile = argv[1];
    pszDestFile = argv[2];
    nBaseAddress = strtol(argv[3], 0, 16);

    pSourceFile = fopen(pszSourceFile, "rb");
    if (!pSourceFile)
    {
        fprintf(stderr, "Couldn't open source file '%s'\n", pszSourceFile);
        return -2;
    }

    /* Get file size */
    fseek(pSourceFile, 0, SEEK_END);
    nFileSize = ftell(pSourceFile);
    rewind(pSourceFile);

    /* Allocate memory for the file */
    pData = malloc(nFileSize);
    if (!pData)
    {
        fclose(pSourceFile);
        fprintf(stderr, "Failed to allocate %lu bytes\n", nFileSize);
        return -3;
    }

    /* Read the whole source file */
    if (!fread(pData, nFileSize, 1, pSourceFile))
    {
        free(pData);
        fclose(pSourceFile);
        fprintf(stderr, "Failed to read %lu bytes from source file\n", nFileSize);
        return -4;
    }

    /* Close source file */
    fclose(pSourceFile);

    /* Open the destination file */
    pDestFile = fopen(pszDestFile, "wb");
    if (!pDestFile)
    {
        free(pData);
        fprintf(stderr, "Couldn't open destination file '%s'\n", pszDestFile);
        return -5;
    }

    /* Calculate table pointers */
    pFileHeader = (IMAGE_FILE_HEADER*)pData;
    pSymbols = (void*)(pData + pFileHeader->PointerToSymbolTable);
    pSectionHeader = (void*)(((char*)(pFileHeader + 1)) + pFileHeader->SizeOfOptionalHeader);

    pSectionOffsets = calloc((size_t)pFileHeader->NumberOfSections + 1,
                             sizeof(*pSectionOffsets));
    pSectionIncluded = calloc((size_t)pFileHeader->NumberOfSections + 1,
                              sizeof(*pSectionIncluded));
    if (!pSectionOffsets || !pSectionIncluded)
    {
        free(pSectionOffsets);
        free(pSectionIncluded);
        free(pData);
        fclose(pDestFile);
        fprintf(stderr, "Failed to allocate section relocation map\n");
        return -8;
    }

    /* First pass: determine the flat output base of every emitted section.
       COFF relocations may refer forward or backward across code sections. */
    nOutputAddress = nBaseAddress;
    for (i = 0; i < pFileHeader->NumberOfSections; i++)
    {
        if (((pSectionHeader->Characteristics & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE)) ==
             (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE)) &&
            (pSectionHeader->SizeOfRawData != 0))
        {
            if (!AlignOutputAddress((unsigned int)nOutputAddress,
                                    GetSectionAlignment(pSectionHeader->Characteristics),
                                    &nAlignedAddress))
            {
                free(pSectionOffsets);
                free(pSectionIncluded);
                free(pData);
                fclose(pDestFile);
                fprintf(stderr, "Section alignment exceeds 32-bit address space\n");
                return -9;
            }
            nOutputAddress = nAlignedAddress;
            pSectionOffsets[i + 1] = (unsigned int)nOutputAddress;
            pSectionIncluded[i + 1] = 1;
            if (nOutputAddress > 0xffffffffUL -
                                 pSectionHeader->SizeOfRawData)
            {
                free(pSectionOffsets);
                free(pSectionIncluded);
                free(pData);
                fclose(pDestFile);
                fprintf(stderr, "Flat image exceeds 32-bit address space\n");
                return -9;
            }
            nOutputAddress += pSectionHeader->SizeOfRawData;
        }
        pSectionHeader++;
    }

    /* Second pass: relocate each section using the output base belonging to
       the referenced symbol's section, then append it in COFF section order. */
    pSectionHeader = (void*)(((char*)(pFileHeader + 1)) + pFileHeader->SizeOfOptionalHeader);
    nCurrentOutputAddress = (unsigned int)nBaseAddress;
    for (i = 0; i < pFileHeader->NumberOfSections; i++)
    {
        if (pSectionIncluded[i + 1])
        {
            nPadding = pSectionOffsets[i + 1] - nCurrentOutputAddress;
            if (nPadding != 0 &&
                (nPadding > sizeof(ZeroPadding) ||
                 fwrite(ZeroPadding, nPadding, 1, pDestFile) != 1))
            {
                free(pSectionOffsets);
                free(pSectionIncluded);
                free(pData);
                fclose(pDestFile);
                fprintf(stderr, "Failed to write section alignment padding\n");
                return -10;
            }
            nCurrentOutputAddress += nPadding;

            if (!RelocateSection(pData, pSectionHeader, pSymbols,
                                 pSectionOffsets, pSectionIncluded,
                                 pFileHeader->NumberOfSections,
                                 (unsigned int)nBaseAddress,
                                 pSectionOffsets[i + 1]))
            {
                free(pSectionOffsets);
                free(pSectionIncluded);
                free(pData);
                fclose(pDestFile);
                return -7;
            }

            if (!fwrite(pData + pSectionHeader->PointerToRawData,
                        pSectionHeader->SizeOfRawData, 1, pDestFile))
            {
                free(pSectionOffsets);
                free(pSectionIncluded);
                free(pData);
                fclose(pDestFile);
                fprintf(stderr, "Failed to write %u bytes to destination file\n",
                        (unsigned int)pSectionHeader->SizeOfRawData);
                return -6;
            }
            nCurrentOutputAddress += pSectionHeader->SizeOfRawData;
        }
        pSectionHeader++;
    }

    free(pSectionOffsets);
    free(pSectionIncluded);
    free(pData);
    fclose(pDestFile);

    return 0;
}
