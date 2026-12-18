/* Build as a user-mode console application and run against a mounted WIM.
 * Supply a trusted, architecture-compatible PE file inside that volume. */
#include <windows.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    HANDLE File, Mapping;
    BYTE *View;
    MEMORY_BASIC_INFORMATION Info;
    IMAGE_DOS_HEADER *Dos;
    int Result = 1;
    if (argc != 2) {
        fprintf(stderr, "usage: mapimage X:\\Windows\\System32\\ntdll.dll\n");
        return 2;
    }
    File = CreateFileA(argv[1], GENERIC_READ | GENERIC_EXECUTE,
                       FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "open failed: %lu\n", GetLastError());
        return 1;
    }
    Mapping = CreateFileMappingW(File, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
    if (!Mapping) {
        fprintf(stderr, "SEC_IMAGE failed: %lu\n", GetLastError());
        CloseHandle(File);
        return 1;
    }
    View = MapViewOfFile(Mapping, FILE_MAP_READ, 0, 0, 0);
    if (View) {
        CloseHandle(File);
        File = INVALID_HANDLE_VALUE;
        Dos = (IMAGE_DOS_HEADER *)View;
        if (VirtualQuery(View, &Info, sizeof(Info)) == sizeof(Info) &&
            Info.Type == MEM_IMAGE && Dos->e_magic == IMAGE_DOS_SIGNATURE &&
            Dos->e_lfanew > 0 && (SIZE_T)Dos->e_lfanew <= Info.RegionSize &&
            Info.RegionSize - (SIZE_T)Dos->e_lfanew >= sizeof(DWORD) &&
            *(DWORD *)(View + Dos->e_lfanew) == IMAGE_NT_SIGNATURE) {
            puts("SEC_IMAGE mapping and header demand read succeeded");
            Result = 0;
        }
        UnmapViewOfFile(View);
    } else fprintf(stderr, "MapViewOfFile failed: %lu\n", GetLastError());
    CloseHandle(Mapping);
    if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    return Result;
}
