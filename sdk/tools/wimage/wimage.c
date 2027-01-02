/*
 * PROJECT:    RC95-OS WIM image utility
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Capture, inspect, verify and extract WIM archives.
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <ctype.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <winioctl.h>
#include <io.h>
#include <fcntl.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#endif
#include <libwim/wim_read.h>
#include <libwim/wim_io.h>
#include <libwim/wim_image.h>
#include <libwim/wim_capture.h>
#include <libwim/sha1.h>

#define WIMAGE_VERSION "0.5"
#define WIMAGE_MAX_RESOURCE_SIZE (UINT64_C(1024) * 1024 * 1024)
#define WIMAGE_SETUP_RESOURCE_SIZE (UINT64_C(128) * 1024 * 1024)
#define WIMAGE_IO_SIZE (256u * 1024u)

static void *WimageAllocate(void *Context, size_t Size)
{
    (void)Context;
    return malloc(Size);
}

static void WimageFree(void *Context, void *Allocation)
{
    (void)Context;
    free(Allocation);
}

static const char *ResourceName(WIM_RESOURCE_KIND Kind)
{
    static const char *Names[WIM_RESOURCE_KIND_COUNT] = {
        "lookup table", "XML data", "boot metadata", "integrity table"
    };
    return (unsigned)Kind < WIM_RESOURCE_KIND_COUNT ? Names[Kind] : "unknown";
}

static const char *CompressionName(uint32_t Flags)
{
    switch (Flags & WIM_HEADER_FLAG_COMPRESSION_MASK) {
    case WIM_HEADER_FLAG_COMPRESS_XPRESS:
    case WIM_HEADER_FLAG_COMPRESS_XPRESS_2: return "XPRESS";
    case WIM_HEADER_FLAG_COMPRESS_LZX: return "LZX";
    case WIM_HEADER_FLAG_COMPRESS_LZMS: return "LZMS";
    default: return "none/unknown";
    }
}

/* Keep the file handle alive while libwim issues bounded, absolute reads.
 * Large archives need not fit in memory. The reader's size_t image-size
 * contract remains the addressability limit on 32-bit hosts. */
static WIM_READER_STATUS WimageReadAt(void *Context, uint64_t Offset, void *Buffer, size_t Length)
{
    WIM_IO *Input = (WIM_IO *)Context;
    if (Offset > INT64_MAX ||
        WimIoSeek(Input, (int64_t)Offset, WIM_IO_SEEK_BEGIN) != WIM_IO_OK ||
        WimIoReadExact(Input, Buffer, Length) != WIM_IO_OK)
        return WIM_READER_BAD_RESOURCE;
    return WIM_READER_OK;
}

static WIM_READER *OpenImageLimited(const char *Path, WIM_IO **Input, uint64_t Limit)
{
    WIM_READER_OPTIONS Options;
    WIM_READER *Reader = NULL;
    uint64_t Length;
    WIM_READER_STATUS Status;
    *Input = NULL;
    if (WimIoOpenFile(Input, Path, WIM_IO_FILE_READ) != WIM_IO_OK)
    {
        fprintf(stderr, "wimage: cannot open '%s'\n", Path);
        return NULL;
    }
    if (WimIoGetSize(*Input, &Length) != WIM_IO_OK || Length > SIZE_MAX || Length > INT64_MAX)
    {
        fprintf(stderr, "wimage: input size exceeds host reader limits: '%s'\n", Path);
        WimIoClose(*Input);
        *Input = NULL;
        return NULL;
    }
    memset(&Options, 0, sizeof(Options));
    Options.StructureSize = sizeof(Options);
    Options.MaximumResourceSize = Limit;
    Options.Allocator.Allocate = WimageAllocate;
    Options.Allocator.Free = WimageFree;
    Status = WimReaderOpenSource(&Reader, (size_t)Length, WimageReadAt, *Input, &Options);
    if (Status != WIM_READER_OK)
    {
        fprintf(stderr, "wimage: cannot parse WIM '%s' (reader status %u)\n", Path, (unsigned)Status);
        WimIoClose(*Input);
        *Input = NULL;
        return NULL;
    }
    return Reader;
}

static WIM_READER *OpenImage(const char *Path, WIM_IO **Input)
{
    return OpenImageLimited(Path, Input, WIMAGE_MAX_RESOURCE_SIZE);
}

static int InspectImage(const char *Path)
{
    WIM_IO *ImageData;
    WIM_READER *Reader = OpenImage(Path, &ImageData);
    WIM_HEADER_INFO Header;
    unsigned I;
    if (!Reader)
        return 1;
    WimReaderGetHeaderInfo(Reader, &Header);
    printf("WIM header: valid\n");
    printf("Version: 0x%08lx\n", (unsigned long)Header.Version);
    printf("Images: %lu\n", (unsigned long)Header.ImageCount);
    printf("Boot index: %lu\n", (unsigned long)Header.BootIndex);
    printf("Part: %u of %u\n", Header.PartNumber, Header.TotalParts);
    printf("Chunk size: %lu bytes\n", (unsigned long)Header.ChunkSize);
    printf("Compression: %s\n", CompressionName(Header.Flags));
    {
        size_t LookupCount = 0, MetadataCount = 0, EntryIndex;
        WIM_READER_STATUS LookupStatus =
            WimReaderGetLookupEntryCount(Reader, &LookupCount);
        if (LookupStatus == WIM_READER_OK) {
            for (EntryIndex = 0; EntryIndex < LookupCount; ++EntryIndex) {
                WIM_LOOKUP_ENTRY Entry;
                if (WimReaderGetLookupEntry(Reader, EntryIndex, &Entry) ==
                    WIM_READER_OK &&
                    (Entry.Resource.Flags & WIM_RESOURCE_FLAG_METADATA))
                    ++MetadataCount;
            }
            printf("Lookup entries: %lu (%lu metadata resources)\n",
                   (unsigned long)LookupCount, (unsigned long)MetadataCount);
        } else {
            printf("Lookup table: unavailable (reader status %u)\n",
                   (unsigned)LookupStatus);
        }
    }
    for (I = 0; I < WIM_RESOURCE_KIND_COUNT; ++I) {
        WIM_RESOURCE_DESCRIPTOR D;
        WimReaderGetResource(Reader, (WIM_RESOURCE_KIND)I, &D);
        if (!D.OriginalSize)
            continue;
        printf("Resource %-16s offset=%llu stored=%llu original=%llu %s\n",
               ResourceName((WIM_RESOURCE_KIND)I),
               (unsigned long long)D.Offset,
               (unsigned long long)D.CompressedSize,
               (unsigned long long)D.OriginalSize,
               (D.Flags & WIM_RESOURCE_FLAG_COMPRESSED) ? "compressed" : "raw");
    }
    WimReaderClose(Reader);
    WimIoClose(ImageData);
    return 0;
}

static int ListImages(const char *Path)
{
    WIM_IO *ImageData;
    WIM_READER *Reader=OpenImage(Path,&ImageData);
    size_t Count,i;
    WIM_READER_STATUS Status;
    if(!Reader) return 1;
    Status=WimReaderGetImageCount(Reader,&Count);
    if(Status!=WIM_READER_OK) {
        fprintf(stderr,"wimage: cannot parse image catalogue (status %u)\n",(unsigned)Status);
        WimReaderClose(Reader); WimIoClose(ImageData); return 1;
    }
    for(i=0;i<Count;i++) {
        WIM_IMAGE_INFO Info;
        Status=WimReaderGetImageInfo(Reader,i,&Info);
        if(Status!=WIM_READER_OK) { WimReaderClose(Reader); WimIoClose(ImageData); return 1; }
        printf("%lu: %s  (%lu directories, %lu files, %llu bytes)\n",
               (unsigned long)Info.Index,Info.Name?Info.Name:"",
               (unsigned long)Info.DirectoryCount,(unsigned long)Info.FileCount,
               (unsigned long long)Info.TotalBytes);
        WimImageInfoFree(Reader,&Info);
    }
    WimReaderClose(Reader); WimIoClose(ImageData); return 0;
}
static void PrintTree(const WIM_DIRECTORY_NODE *Node,unsigned Depth)
{
    size_t i;
    for(i=0;i<Depth;i++) fputs("  ",stdout);
    printf("%s%s",Node->Name?Node->Name:"<root>",Node->IsDirectory?"/":"");
    if(!Node->IsDirectory && Node->HasMainStream)
        printf(" (%llu bytes)",(unsigned long long)Node->MainStreamSize);
    putchar(10);
    for(i=0;i<Node->ChildCount;i++) PrintTree(Node->Children[i],Depth+1);
}

static int ParseImageIndex(const char *text, size_t *zeroBased);
static int ExtractXml(const char *ImagePath, const char *OutputPath);

static int ListTree(const char *Path,const char *IndexText)
{
    WIM_IO *ImageData; WIM_READER *Reader=OpenImage(Path,&ImageData);
    size_t ImageIndex; WIM_DIRECTORY_NODE *Root=NULL;
    WIM_READER_STATUS Status;
    if(!Reader) return 1;
    if(!ParseImageIndex(IndexText,&ImageIndex)) { fprintf(stderr,"wimage: invalid image index\n"); WimReaderClose(Reader); WimIoClose(ImageData); return 2; }
    Status=WimReaderLoadImageDirectoryTree(Reader,ImageIndex,&Root);
    if(Status!=WIM_READER_OK) {
        fprintf(stderr,"wimage: cannot load image directory tree (status %u)\n",(unsigned)Status);
        WimReaderClose(Reader); WimIoClose(ImageData); return 1;
    }
    PrintTree(Root,0); WimImageDirectoryTreeFree(Reader,Root);
    WimReaderClose(Reader); WimIoClose(ImageData); return 0;
}


static int ParseImageIndex(const char *text, size_t *zeroBased)
{
    char *end;
    unsigned long long value;
    const char *digit;
    if (!text || !text[0] || !zeroBased) return 0;
    for (digit = text; *digit; ++digit)
        if (*digit < '0' || *digit > '9') return 0;
    errno = 0;
    value = strtoull(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0' || value == 0 ||
        value - 1 > (unsigned long long)SIZE_MAX) return 0;
    *zeroBased = (size_t)(value - 1);
    return 1;
}

#define WIMAGE_PATH_CAPACITY 4096
static int SafeComponent(const char *s) {
    size_t n,i; if(!s||!s[0]||!strcmp(s,".")||!strcmp(s,"..")) return 0;
    n=strlen(s); if(s[0]=='/'||s[0]=='\\'||s[n-1]=='.'||s[n-1]==' ') return 0;
    for(i=0;i<n;i++){ unsigned char c=(unsigned char)s[i]; if(c<32||c=='/'||c=='\\'||c==':'||c=='*'||c=='?'||c=='"'||c=='<'||c=='>'||c=='|') return 0; }
    {
        char base[8]; size_t k=0;
        while(k<n && s[k]!='.' && k<sizeof(base)-1) { base[k]=(char)toupper((unsigned char)s[k]); ++k; }
        base[k]=0;
        if(!strcmp(base,"CON")||!strcmp(base,"AUX")||!strcmp(base,"NUL")||
           !strcmp(base,"PRN")||!strcmp(base,"CONIN$")||!strcmp(base,"CONOUT$")||
           (k==4&&((!strncmp(base,"COM",3)||!strncmp(base,"LPT",3))&&base[3]>='1'&&base[3]<='9'))) return 0;
    }
    return 1;
}
#ifdef _WIN32
/* Dentry names are UTF-8, not in the host ANSI code page. */
static int WidePath(const char *Path, wchar_t Wide[WIMAGE_PATH_CAPACITY])
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Path, -1,
                               Wide, WIMAGE_PATH_CAPACITY) != 0;
}

static int ArgumentPath(const char *Path, char Utf8[WIMAGE_PATH_CAPACITY])
{
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    return MultiByteToWideChar(CP_ACP, 0, Path, -1, Wide, WIMAGE_PATH_CAPACITY) &&
           WideCharToMultiByte(CP_UTF8, 0, Wide, -1, Utf8, WIMAGE_PATH_CAPACITY, NULL, NULL);
}
#endif

static int RemoveOutput(const char *Path)
{
#ifdef _WIN32
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    return WidePath(Path, Wide) && DeleteFileW(Wide);
#else
    return unlink(Path) == 0;
#endif
}

static int IsSafeDirectory(const char *p) {
#ifdef _WIN32
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    DWORD a=WidePath(p,Wide)?GetFileAttributesW(Wide):INVALID_FILE_ATTRIBUTES; return a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st; return lstat(p,&st)==0&&S_ISDIR(st.st_mode)&&!S_ISLNK(st.st_mode);
#endif
}
static int MakeChildDirectory(const char *p) {
#ifdef _WIN32
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    if(!WidePath(p,Wide)) return 0;
    if(CreateDirectoryW(Wide,NULL)) return 1;
    return GetLastError()==ERROR_ALREADY_EXISTS&&IsSafeDirectory(p);
#else
    if(mkdir(p,0700)==0) return 1;
    return errno==EEXIST&&IsSafeDirectory(p);
#endif
}
static int BuildChildPath(char *o,size_t cap,const char *parent,const char *part) {
    size_t a=strlen(parent),b=strlen(part),sep;
    if(!SafeComponent(part)||a>=cap) return 0;
    sep=(a&&parent[a-1]!='/'&&parent[a-1]!='\\')?1u:0u;
    if(sep>=cap-a || b>=cap-a-sep) return 0;
    memcpy(o,parent,a); if(sep) o[a++]=
#ifdef _WIN32
    '\\';
#else
    '/';
#endif
    memcpy(o+a,part,b+1); return 1;
}
static int OpenNewFile(const char *Path)
{
#ifdef _WIN32
    wchar_t Wide[WIMAGE_PATH_CAPACITY];
    if (!WidePath(Path, Wide)) return -1;
    return _wopen(Wide, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    return open(Path, O_WRONLY | O_CREAT | O_EXCL
#ifdef O_NOFOLLOW
                | O_NOFOLLOW
#endif
                , 0600);
#endif
}

static int WriteExact(int Fd, const uint8_t *Data, size_t Length)
{
    while (Length)
    {
#ifdef _WIN32
        int Done = _write(Fd, Data, (unsigned)(Length > WIMAGE_IO_SIZE ? WIMAGE_IO_SIZE : Length));
#else
        ssize_t Done = write(Fd, Data, Length > WIMAGE_IO_SIZE ? WIMAGE_IO_SIZE : Length);
#endif
        if (Done < 0 && errno == EINTR) continue;
        if (Done <= 0) return 0;
        Data += Done;
        Length -= (size_t)Done;
    }
    return 1;
}

static int ExtractXml(const char *ImagePath, const char *OutputPath)
{
    WIM_IO *ImageData;
    uint8_t *XmlData;
    WIM_READER *Reader = OpenImage(ImagePath, &ImageData);
    WIM_RESOURCE_DESCRIPTOR Descriptor;
    size_t OutputUsed = 0;
    WIM_READER_STATUS Status;
    const char *Destination = OutputPath;
    int Fd, Ok;
#ifdef _WIN32
    char Utf8[WIMAGE_PATH_CAPACITY];
#endif
    if (!Reader)
        return 1;
    Status = WimReaderGetResource(Reader, WIM_RESOURCE_XML_DATA, &Descriptor);
    if (Status != WIM_READER_OK || !Descriptor.OriginalSize ||
        Descriptor.OriginalSize > WIMAGE_MAX_RESOURCE_SIZE) {
        fprintf(stderr, "wimage: WIM has no usable XML resource\n");
        WimReaderClose(Reader);
        WimIoClose(ImageData);
        return 1;
    }
    XmlData = (uint8_t *)malloc((size_t)Descriptor.OriginalSize);
    if (!XmlData) {
        fprintf(stderr, "wimage: out of memory\n");
        WimReaderClose(Reader);
        WimIoClose(ImageData);
        return 1;
    }
    Status = WimReaderReadResource(Reader, &Descriptor, XmlData,
                                   (size_t)Descriptor.OriginalSize,
                                   &OutputUsed);
    if (Status != WIM_READER_OK) {
        fprintf(stderr, "wimage: XML resource decode failed (status %u)\n",
                (unsigned)Status);
        free(XmlData);
        WimReaderClose(Reader);
        WimIoClose(ImageData);
        return 1;
    }
#ifdef _WIN32
    Destination = ArgumentPath(OutputPath, Utf8) ? Utf8 : NULL;
#endif
    /* Never overwrite: the output could be the archive itself. */
    Fd = Destination ? OpenNewFile(Destination) : -1;
    Ok = Fd >= 0 && WriteExact(Fd, XmlData, OutputUsed);
#ifdef _WIN32
    if (Fd >= 0 && _close(Fd)) Ok = 0;
#else
    if (Fd >= 0 && close(Fd)) Ok = 0;
#endif
    if (!Ok) {
        fprintf(stderr, "wimage: cannot create or write '%s' (it must not already exist)\n", OutputPath);
        if (Fd >= 0 && !RemoveOutput(Destination))
            fprintf(stderr, "wimage: cannot remove incomplete output '%s'\n", OutputPath);
        free(XmlData);
        WimReaderClose(Reader);
        WimIoClose(ImageData);
        return 1;
    }
    printf("Extracted %lu bytes of WIM XML to %s\n",
           (unsigned long)OutputUsed, OutputPath);
    free(XmlData);
    WimReaderClose(Reader);
    WimIoClose(ImageData);
    return 0;
}

static int SeekOutput(int Fd, uint64_t Position)
{
    if (Position > INT64_MAX) return 0;
#ifdef _WIN32
    return _lseeki64(Fd, (int64_t)Position, SEEK_SET) >= 0;
#else
    return (uint64_t)(off_t)Position == Position && lseek(Fd, (off_t)Position, SEEK_SET) >= 0;
#endif
}

static int SetOutputLength(int Fd, uint64_t Length)
{
    if (Length > INT64_MAX) return 0;
#ifdef _WIN32
    return SeekOutput(Fd, Length) && SetEndOfFile((HANDLE)_get_osfhandle(Fd));
#else
    return (uint64_t)(off_t)Length == Length && ftruncate(Fd, (off_t)Length) == 0;
#endif
}

/* The output must not exist. Hash decompressed bytes, including holes, and
 * delete only the file created by this call if any I/O or hash check fails. */
static int ExtractStream(WIM_READER *Reader, const char *Path, uint64_t Size,
                         int HasLookup, size_t LookupIndex, const uint8_t Sha1[20], int Sparse)
{
    WIM_LOOKUP_ENTRY Entry;
    WIM_SHA1_CONTEXT Hash;
    uint8_t Digest[20], *Buffer = NULL;
    uint64_t Offset = 0;
    int Fd, Ok = 0;
    WIM_READER_STATUS Status;
    if (Size > INT64_MAX || (!HasLookup && Size)) return 0;
    if (HasLookup)
    {
        Status = WimReaderGetLookupEntry(Reader, LookupIndex, &Entry);
        if (Status != WIM_READER_OK || Entry.PartNumber != Reader->Header.PartNumber ||
            Entry.Resource.OriginalSize != Size || memcmp(Entry.Sha1, Sha1, sizeof(Digest)))
            return 0;
    }
    if (Size)
    {
        Buffer = (uint8_t *)malloc(WIMAGE_IO_SIZE);
        if (!Buffer) return 0;
    }
    Fd = OpenNewFile(Path);
    if (Fd < 0) { free(Buffer); return 0; }
#ifdef _WIN32
    if (Sparse)
    {
        DWORD Returned = 0;
        if (!DeviceIoControl((HANDLE)_get_osfhandle(Fd), FSCTL_SET_SPARSE,
                             NULL, 0, NULL, 0, &Returned, NULL))
        {
            if (Sparse == 2) goto Done;
            Sparse = 0;
        }
    }
#endif
    WimSha1Initialize(&Hash);
    while (Offset < Size)
    {
        size_t Count = Size - Offset < WIMAGE_IO_SIZE ? (size_t)(Size - Offset) : WIMAGE_IO_SIZE;
        size_t Used = 0, I = 0;
        Status = WimReaderReadResourceRange(Reader, &Entry.Resource, Offset, Buffer, Count, &Used);
        if (Status != WIM_READER_OK || Used != Count) goto Done;
        WimSha1Update(&Hash, Buffer, Count);
        /* Seek over completely zero chunks on sparse files; short mixed
         * chunks remain byte-exact, even on filesystems without sparse I/O. */
        if (Sparse)
            while (I < Count && !Buffer[I]) ++I;
        if (Sparse && I == Count)
        {
            if (!SeekOutput(Fd, Offset + Count)) goto Done;
        }
        else if (!WriteExact(Fd, Buffer, Count))
            goto Done;
        Offset += Count;
    }
    WimSha1Finalize(&Hash, Digest);
    if (HasLookup && memcmp(Digest, Sha1, sizeof(Digest))) goto Done;
    if (Sparse && !SetOutputLength(Fd, Size)) goto Done;
#ifdef _WIN32
    Ok = _commit(Fd) == 0;
#else
    Ok = fsync(Fd) == 0;
#endif
Done:
#ifdef _WIN32
    if (_close(Fd)) Ok = 0;
#else
    if (close(Fd)) Ok = 0;
#endif
    free(Buffer);
    if (!Ok)
    {
        fprintf(stderr, "wimage: stream extraction failed: '%s'\n", Path);
        if (!RemoveOutput(Path)) fprintf(stderr, "wimage: cannot remove incomplete output '%s'\n", Path);
    }
    return Ok;
}

static void StreamSlug(char *o,size_t cap,const char *s) {
    size_t i,j=0; for(i=0;s[i]&&j+1<cap;i++){unsigned char c=(unsigned char)s[i];o[j++]=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.')?(char)c:'_';}
    o[j]=0; if(!j&&cap>1){o[0]='_';o[1]=0;}
}

static int ExtractNamedStreams(WIM_READER *r,const WIM_DIRECTORY_NODE *n,const char *parent)
{
    size_t i;
    for(i=0;i<n->NamedStreamCount;i++) {
        const WIM_NAMED_STREAM *s=&n->NamedStreams[i];
        char side[WIMAGE_PATH_CAPACITY],component[WIMAGE_PATH_CAPACITY],slug[WIMAGE_PATH_CAPACITY];
        StreamSlug(slug,sizeof(slug),s->Name);
        {
            size_t NameLength = strlen(n->Name), SlugLength = strlen(slug);
            static const char Suffix[] = ".wimstream.";
            if (NameLength >= sizeof(component) ||
                sizeof(Suffix) + SlugLength > sizeof(component) - NameLength) return 0;
            memcpy(component,n->Name,NameLength);
            memcpy(component+NameLength,Suffix,sizeof(Suffix)-1);
            memcpy(component+NameLength+sizeof(Suffix)-1,slug,SlugLength+1);
        }
        if(!BuildChildPath(side,sizeof(side),parent,component) ||
           !ExtractStream(r,side,s->Size,s->HasLookup,s->LookupIndex,s->Sha1,0)) return 0;
    }
    return 1;
}

static int ExtractNode(WIM_READER *r,const WIM_DIRECTORY_NODE *n,const char *parent) {
    char path[WIMAGE_PATH_CAPACITY]; size_t i;
    if(!BuildChildPath(path,sizeof(path),parent,n->Name)) return 0;
    /* Never turn a reparse object into an ordinary file without warning. */
    if(n->Attributes & 0x400u) {
        fprintf(stderr,"wimage: reparse-point extraction is unsupported: '%s'\n",path);
        return 0;
    }
    if(n->IsDirectory){
        if(!MakeChildDirectory(path))return 0;
        for(i=0;i<n->ChildCount;i++)if(!ExtractNode(r,n->Children[i],path))return 0;
    } else if(!ExtractStream(r,path,n->MainStreamSize,n->HasMainStream,
                             n->MainStreamLookupIndex,n->MainSha1,(n->Attributes&0x200u)!=0))return 0;
    return ExtractNamedStreams(r,n,parent);
}
static int ExtractImage(const char *image,const char *idx,const char *dest) {
    WIM_IO *bytes;WIM_READER *r=OpenImage(image,&bytes);WIM_DIRECTORY_NODE *root=NULL;size_t index;WIM_READER_STATUS st;size_t i;int ok=1;
    if(!r)return 1;
#ifdef _WIN32
    char Utf8[WIMAGE_PATH_CAPACITY];
    if(!ArgumentPath(dest,Utf8)){WimReaderClose(r);WimIoClose(bytes);return 2;}
    dest=Utf8;
#endif
    if(!ParseImageIndex(idx,&index)){WimReaderClose(r);WimIoClose(bytes);return 2;}
    if(!IsSafeDirectory(dest)){fprintf(stderr,"wimage: destination must exist and must not be a symlink/reparse point\n");WimReaderClose(r);WimIoClose(bytes);return 2;}
    st=WimReaderLoadImageDirectoryTree(r,index,&root);
    if(st!=WIM_READER_OK){fprintf(stderr,"wimage: cannot load image tree (status %u)\n",(unsigned)st);WimReaderClose(r);WimIoClose(bytes);return 1;}
    for(i=0;i<root->ChildCount;i++)if(!ExtractNode(r,root->Children[i],dest)){fprintf(stderr,"wimage: extraction stopped at '%s' (unsafe path, existing target, or stream read/write failure)\n",root->Children[i]->Name?root->Children[i]->Name:"<unnamed>");ok=0;break;}
    WimImageDirectoryTreeFree(r,root);WimReaderClose(r);WimIoClose(bytes);return ok?0:1;
}

#include "wimage_apply.h"

static int EqualName(const char *A, const char *B)
{
    if (!A || !B) return 0;
    while (*A && *B)
    {
        unsigned char a = (unsigned char)*A++, b = (unsigned char)*B++;
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return 0;
    }
    return !*A && !*B;
}

static const WIM_DIRECTORY_NODE *FindChild(const WIM_DIRECTORY_NODE *Parent, const char *Name)
{
    size_t I;
    for (I = 0; Parent && I < Parent->ChildCount; ++I)
        if (EqualName(Parent->Children[I]->Name, Name)) return Parent->Children[I];
    return NULL;
}

/* Match the current Setup restrictions, including its reserved journal
 * namespace. No captured image may silently lose data streams or links. */
static int ValidatePortableTree(const WIM_DIRECTORY_NODE *Node, size_t PathUnits, unsigned Depth, int Install)
{
    size_t I, J, Length;
    const char *Reason = "unsupported metadata";
    if (Depth > 256 || Node->NamedStreamCount || Node->HardLinkGroupId ||
        (Node->Attributes & (0x40u | 0x400u | 0x1000u | 0x4000u))) goto Bad;
    if (Depth)
    {
        Reason = "unsafe filename";
        if (!SafeComponent(Node->Name)) goto Bad;
        /* Reserve room for the native volume prefix and, for Setup, the
         * longest transactional staging suffix. */
        {
            const unsigned char *P = (const unsigned char *)Node->Name;
            Length = 0;
            /* libwim has already validated UTF-8 conversion. Count UTF-16
             * units without treating multibyte names as too long. */
            for (; *P; ++P)
                if ((*P & 0xc0u) != 0x80u) Length += (*P >= 0xf0u) ? 2u : 1u;
        }
        Reason = "path exceeds consumer limit";
        if (Length > (Install ? 255 - sizeof(".rc95-wim-backup") + 1 : 255) ||
            PathUnits + Length + 1 > 900) goto Bad;
        PathUnits += Length + 1;
        if (Install)
        {
            size_t Bytes = strlen(Node->Name);
            static const char *Suffixes[] = {".rc95-wim-stage", ".rc95-wim-backup", ".rc95-rollback"};
            size_t K;
            Reason = "reserved Setup recovery name";
            for (K = 0; K < sizeof(Suffixes)/sizeof(Suffixes[0]); ++K)
            {
                size_t Suffix = strlen(Suffixes[K]);
                if (Bytes >= Suffix && EqualName(Node->Name+Bytes-Suffix,Suffixes[K])) goto Bad;
            }
        }
        Reason = "reserved Setup recovery name";
        if (Install &&
            (EqualName(Node->Name,"rc95wim.dir") ||
             EqualName(Node->Name,"rc95wim.dir.rc95-wim-stage") ||
             EqualName(Node->Name,"rc95wim.recovery") ||
             EqualName(Node->Name,"rc95wim.stage.recovery"))) goto Bad;
    }
    for (I = 0; I < Node->ChildCount; ++I)
    {
        for (J = 0; J < I; ++J)
            if (EqualName(Node->Children[I]->Name,Node->Children[J]->Name))
            {
                fprintf(stderr,"wimage: conflicting names '%s' and '%s' in '%s'\n",
                        Node->Children[I]->Name,Node->Children[J]->Name,
                        Node->Name ? Node->Name : "<root>");
                return 0;
            }
        if (!ValidatePortableTree(Node->Children[I],PathUnits,Depth+1,Install)) return 0;
    }
    return 1;
Bad:
    fprintf(stderr,"wimage: %s at '%s'\n", Reason,
            Node->Name && Node->Name[0] ? Node->Name : "<root>");
    return 0;
}

enum VerifyMode { VerifyGeneral, VerifyInstall, VerifyBoot };

static int VerifyImage(const char *Path, enum VerifyMode Mode)
{
    WIM_IO *Input;
    WIM_READER *Reader = OpenImageLimited(Path, &Input,
        Mode != VerifyGeneral ? WIMAGE_SETUP_RESOURCE_SIZE : WIMAGE_MAX_RESOURCE_SIZE);
    WIM_HEADER_INFO Header;
    WIM_READER_STATUS Status;
    size_t Count, I, FailedIndex;
    uint8_t *Buffer = NULL;
    int Integrity = 0, Result = 1;
    const char *Phase = "header";

    if (!Reader) return 1;
    Status = WimReaderGetHeaderInfo(Reader,&Header);
    if (Status != WIM_READER_OK) goto Done;
    if (Header.TotalParts != 1 || Header.PartNumber != 1)
    {
        fprintf(stderr,"wimage: complete verification requires a single-part WIM\n");
        Result = Mode == VerifyGeneral ? 3 : 1;
        goto Done;
    }
    if (Mode != VerifyGeneral &&
        (Header.ImageCount != 1 || Header.BootIndex != (Mode == VerifyBoot ? 1u : 0u)))
    {
        fprintf(stderr,"wimage: unexpected image count or boot index\n");
        goto Done;
    }
    Phase = "verification buffer allocation";
    Buffer = (uint8_t *)malloc(WIMAGE_IO_SIZE);
    if (!Buffer) { Status = WIM_READER_OUT_OF_MEMORY; goto Done; }
    Phase = "integrity table";
    Status = WimReaderVerifyIntegrity(Reader,Buffer,WIMAGE_IO_SIZE,&Integrity);
    if (Status != WIM_READER_OK) {
        fprintf(stderr,"wimage: WIM integrity table failed (status %u)\n",(unsigned)Status);
        goto Done;
    }
    Phase = "resource SHA-1";
    Status = WimReaderVerifyResourcesEx(Reader,Buffer,WIMAGE_IO_SIZE,&FailedIndex);
    if (Status != WIM_READER_OK) {
        WIM_LOOKUP_ENTRY Entry;
        if (FailedIndex != SIZE_MAX &&
            WimReaderGetLookupEntry(Reader,FailedIndex,&Entry) == WIM_READER_OK)
            fprintf(stderr,"wimage: resource SHA-1 verification failed at lookup entry %llu (offset %llu, size %llu, status %u)\n",
                    (unsigned long long)FailedIndex,(unsigned long long)Entry.Resource.Offset,
                    (unsigned long long)Entry.Resource.OriginalSize,(unsigned)Status);
        else
            fprintf(stderr,"wimage: lookup table verification failed (status %u)\n",(unsigned)Status);
        goto Done;
    }
    Phase = "image catalogue";
    Status = WimReaderGetImageCount(Reader,&Count);
    if (Status != WIM_READER_OK || Count != Header.ImageCount || !Count) goto Done;
    for (I=0;I<Count;++I)
    {
        WIM_DIRECTORY_NODE *Root = NULL;
        WIM_FILE_INDEX Index;
        const WIM_DIRECTORY_NODE *System, *System32;
        int Valid = 1;
        Phase = "image directory tree";
        Status = WimReaderLoadImageDirectoryTree(Reader,I,&Root);
        if (Status != WIM_READER_OK) goto Done;
        memset(&Index,0,sizeof(Index));
        Phase = "image file index";
        Status = WimImageBuildFileIndex(Reader,Root,&Index);
        if (Status != WIM_READER_OK) Valid = 0;
        if (Valid)
        {
            size_t J;
            Phase = "reparse metadata";
            for (J=0; J<Index.Count; ++J)
            {
                const WIM_DIRECTORY_NODE *Node = Index.Entries[J];
                size_t Used;
                if (!Node->ReparseTag) continue;
                Status = WimImageReadReparsePoint(Reader,Node,Buffer,WIMAGE_IO_SIZE,&Used);
                if (Status != WIM_READER_OK)
                {
                    fprintf(stderr,"wimage: invalid reparse payload at '%s' (status %u)\n",
                            Node->Name ? Node->Name : "<root>",(unsigned)Status);
                    Valid = 0;
                    break;
                }
            }
        }
        if (Valid && Mode != VerifyGeneral)
        {
            Phase = "portable media layout";
            System = FindChild(Root,Mode == VerifyBoot ? "Windows" : "WINNT");
            System32 = FindChild(System,"system32");
            Valid = System && System->IsDirectory && System32 && System32->IsDirectory;
            if (!Valid) fprintf(stderr,"wimage: required system directory is missing\n");
            if (Valid) Valid = ValidatePortableTree(Root,0,0,Mode == VerifyInstall);
            if (Valid && Mode == VerifyBoot)
            {
                static const char *Files[] = {"ntoskrnl.exe","hal.dll","ntdll.dll"};
                static const char *Drivers[] = {"ramdisk.sys","wimfs.sys","acpi.sys","disk.sys",
                    "partmgr.sys","i8042prt.sys","kbdclass.sys","mouclass.sys"};
                const WIM_DIRECTORY_NODE *Hive = FindChild(FindChild(System32,"config"),"system");
                const WIM_DIRECTORY_NODE *DriverDirectory = FindChild(System32,"drivers");
                size_t J;
                Valid = Hive && !Hive->IsDirectory && Hive->MainStreamSize;
                if (!Valid) fprintf(stderr,"wimage: boot SYSTEM hive missing or empty\n");
                for (J=0; Valid && J<sizeof(Files)/sizeof(Files[0]); ++J)
                {
                    const WIM_DIRECTORY_NODE *File = FindChild(System32,Files[J]);
                    Valid = File && !File->IsDirectory && File->MainStreamSize;
                    if (!Valid) fprintf(stderr,"wimage: boot system file missing: %s\n",Files[J]);
                }
                for (J=0; Valid && J<sizeof(Drivers)/sizeof(Drivers[0]); ++J)
                {
                    const WIM_DIRECTORY_NODE *File = FindChild(DriverDirectory,Drivers[J]);
                    Valid = File && !File->IsDirectory && File->MainStreamSize;
                    if (!Valid) fprintf(stderr,"wimage: boot driver missing: %s\n",Drivers[J]);
                }
            }
        }
        WimImageFreeFileIndex(Reader,&Index);
        WimImageDirectoryTreeFree(Reader,Root);
        if (!Valid) goto Done;
    }
    printf("Verified %lu image(s), resource SHA-1 hashes and directory metadata; integrity table: %s\n",
           (unsigned long)Count,Integrity ? "verified" : "not present");
    Result = 0;
Done:
    if (Result == 1)
    {
        if (Status == WIM_READER_OK)
            fprintf(stderr,"wimage: verification failed for '%s' during %s (media policy)\n",Path,Phase);
        else
            fprintf(stderr,"wimage: verification failed for '%s' during %s (reader status %u)\n",
                    Path,Phase,(unsigned)Status);
    }
    free(Buffer);
    WimReaderClose(Reader);
    WimIoClose(Input);
    return Result;
}

/* The checked capture must never publish an image that failed media
 * verification. Use a private sibling directory so the final replacement
 * remains on the same volume. Existing output is untouched on failure. */
static int CaptureValidatedInstall(const char *Source,const char *Output,
                                   const WIM_CAPTURE_OPTIONS *Options)
{
    char Stage[WIMAGE_PATH_CAPACITY], Temp[WIMAGE_PATH_CAPACITY];
    const char *Destination=Output, *CapturePath=Temp;
    WIM_CAPTURE_STATUS Status;
    int Result=1;
#ifdef _WIN32
    char Utf8[WIMAGE_PATH_CAPACITY], AnsiTemp[WIMAGE_PATH_CAPACITY];
    wchar_t WideTemp[WIMAGE_PATH_CAPACITY], WideOutput[WIMAGE_PATH_CAPACITY];
    wchar_t RoundTrip[WIMAGE_PATH_CAPACITY];
    if(!ArgumentPath(Output,Utf8)) return 1;
    Destination=Utf8;
#endif
    if(!CreateStage(Destination,Stage))
    {
        fprintf(stderr,"wimage: cannot create verification staging directory for '%s'\n",Output);
        return 1;
    }
    /* Never recurse into our own staging directory if the caller asks to
     * create an installation WIM inside the tree being captured. */
#ifdef _WIN32
    {
        wchar_t SourceWide[WIMAGE_PATH_CAPACITY], FullSource[WIMAGE_PATH_CAPACITY];
        wchar_t StageWide[WIMAGE_PATH_CAPACITY], FullStage[WIMAGE_PATH_CAPACITY];
        DWORD SourceLength,StageLength;
        if(!MultiByteToWideChar(CP_ACP,0,Source,-1,SourceWide,WIMAGE_PATH_CAPACITY) ||
           !WidePath(Stage,StageWide)) goto Done;
        SourceLength=GetFullPathNameW(SourceWide,WIMAGE_PATH_CAPACITY,FullSource,NULL);
        StageLength=GetFullPathNameW(StageWide,WIMAGE_PATH_CAPACITY,FullStage,NULL);
        if(!SourceLength || SourceLength>=WIMAGE_PATH_CAPACITY ||
           !StageLength || StageLength>=WIMAGE_PATH_CAPACITY) goto Done;
        if(StageLength>=SourceLength &&
           !_wcsnicmp(FullSource,FullStage,SourceLength) &&
           (FullSource[SourceLength-1]==L'\\' || FullStage[SourceLength]==L'\\' ||
            FullStage[SourceLength]==0))
        {
            fprintf(stderr,"wimage: installation output must be outside the captured tree\n");
            goto Done;
        }
    }
#else
    {
        char *FullSource=realpath(Source,NULL), *FullStage=realpath(Stage,NULL);
        size_t Length=FullSource?strlen(FullSource):0;
        int Inside=FullSource && FullStage && !strncmp(FullSource,FullStage,Length) &&
                   (FullSource[Length-1]=='/' || FullStage[Length]=='/' || FullStage[Length]==0);
        int Located=FullSource && FullStage;
        free(FullSource);
        free(FullStage);
        if(!Located) goto Done;
        if(Inside)
        {
            fprintf(stderr,"wimage: installation output must be outside the captured tree\n");
            goto Done;
        }
    }
#endif
    if(!BuildChildPath(Temp,sizeof(Temp),Stage,"archive.wim")) goto Done;
#ifdef _WIN32
    if(!WidePath(Temp,WideTemp) || !WidePath(Destination,WideOutput) ||
       !WideCharToMultiByte(CP_ACP,0,WideTemp,-1,AnsiTemp,
                            sizeof(AnsiTemp),NULL,NULL) ||
       !MultiByteToWideChar(CP_ACP,0,AnsiTemp,-1,RoundTrip,WIMAGE_PATH_CAPACITY) ||
       wcscmp(WideTemp,RoundTrip)) goto Done;
    CapturePath=AnsiTemp;
#endif
    Status=WimCaptureDirectory(Source,CapturePath,Options);
    if(Status!=WIM_CAPTURE_OK)
    {
        fprintf(stderr,"wimage: capture failed (status %u)\n",(unsigned)Status);
        goto Done;
    }
    if(VerifyImage(CapturePath,VerifyInstall)!=0) goto Done;
#ifdef _WIN32
    if(!MoveFileExW(WideTemp,WideOutput,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
#else
    if(rename(Temp,Output)!=0)
#endif
    {
        fprintf(stderr,"wimage: cannot publish verified installation image '%s'\n",Output);
        goto Done;
    }
    printf("Captured and verified filesystem '%s' to %s\n",Source,Output);
    Result=0;
Done:
    if(!RemoveStage(Stage))
        fprintf(stderr,"wimage: cannot remove capture staging directory '%s'\n",Stage);
    return Result;
}

static int CaptureImage(const char *source,const char *output,const char *name,int boot,int portable,int install)
{
    WIM_CAPTURE_OPTIONS options;
    WIM_CAPTURE_STATUS status;
    memset(&options,0,sizeof(options));
    options.StructureSize=sizeof(options);
    options.BootIndex=boot?1:0;
    options.Flags=portable?WIM_CAPTURE_PORTABLE:0;
    options.ImageName=name&&name[0]?name:"Captured Image";
#ifdef _WIN32
    if(!portable)
    {
        EnablePrivilege("SeBackupPrivilege");
        if(!EnablePrivilege("SeSecurityPrivilege"))
            fprintf(stderr,"wimage: SeSecurityPrivilege unavailable; audit ACLs will not be captured\n");
    }
#endif
    if(install) return CaptureValidatedInstall(source,output,&options);
    status=WimCaptureDirectory(source,output,&options);
    if(status!=WIM_CAPTURE_OK) {
        fprintf(stderr,"wimage: capture failed (status %u)\n",(unsigned)status);
        return 1;
    }
    printf("Captured filesystem '%s' to %s\n",source,output);
    return 0;
}

static void PrintUsage(const char *Program)
{
    printf("Usage:\n");
    printf("  %s --help\n", Program);
    printf("  %s --version\n", Program);
    printf("  %s inspect <image.wim>\n", Program);
    printf("  %s verify <image.wim>\n", Program);
    printf("  %s verify-install <install.wim>\n", Program);
    printf("  %s verify-boot <boot.wim>\n", Program);
    printf("  %s extract-xml <image.wim> <new-output.xml>\n", Program);
    printf("  %s list-images <image.wim>\n", Program);
    printf("  %s list-tree <image.wim> <image-index>\n", Program);
    printf("  %s extract <image.wim> <image-index> <existing-directory>\n", Program);
    printf("  %s apply <image.wim> <image-index> <new-directory> [--data-only]\n", Program);
    printf("  %s extract <image.wim> <image-index> <new-directory> --atomic [--data-only]\n", Program);
    printf("    apply stages a complete image beside a nonexistent destination, then publishes it.\n"
           "    Windows restores native metadata by default; --data-only uses portable extraction.\n");
    printf("  %s capture <source-directory> <output.wim> [image-name] [--boot|--install] [--portable]\n", Program);
    printf("    --install verifies a Setup-compatible WINNT image before replacing the output.\n"
           "    Put the output outside the captured tree. --portable omits host ACLs and\n"
           "    rejects unsupported streams/reparse objects. Not for filesystem backups.\n");
}

int main(int argc, char **argv)
{
    if (argc == 2 &&
        (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        PrintUsage(argv[0]);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("wimage %s\n", WIMAGE_VERSION);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "inspect") == 0)
        return InspectImage(argv[2]);
    if (argc == 3 && strcmp(argv[1], "verify") == 0)
        return VerifyImage(argv[2], VerifyGeneral);
    if (argc == 3 && strcmp(argv[1], "verify-install") == 0)
        return VerifyImage(argv[2], VerifyInstall);
    if (argc == 3 && strcmp(argv[1], "verify-boot") == 0)
        return VerifyImage(argv[2], VerifyBoot);
    if (argc == 4 && strcmp(argv[1], "extract-xml") == 0)
        return ExtractXml(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "list-images") == 0)
        return ListImages(argv[2]);
    if (argc == 4 && strcmp(argv[1], "list-tree") == 0)
        return ListTree(argv[2], argv[3]);
    if ((argc == 5 || (argc == 6 && !strcmp(argv[5], "--data-only"))) &&
        !strcmp(argv[1], "apply"))
        return ApplyImage(argv[2], argv[3], argv[4], argc == 6);
    if ((argc == 6 || (argc == 7 && !strcmp(argv[6], "--data-only"))) &&
        !strcmp(argv[1], "extract") && !strcmp(argv[5], "--atomic"))
        return ApplyImage(argv[2], argv[3], argv[4], argc == 7);
    if (argc == 5 && strcmp(argv[1], "extract") == 0)
        return ExtractImage(argv[2], argv[3], argv[4]);
    if (argc >= 4 && strcmp(argv[1], "capture") == 0)
    {
        const char *Name = NULL;
        int Boot = 0, Portable = 0, Install = 0, I;
        for (I = 4; I < argc; ++I)
        {
            if (!strcmp(argv[I],"--boot") && !Boot && !Install) Boot = 1;
            else if (!strcmp(argv[I],"--install") && !Boot && !Install) Install = 1;
            else if (!strcmp(argv[I],"--portable") && !Portable) Portable = 1;
            else if (argv[I][0] != '-' && !Name) Name = argv[I];
            else { PrintUsage(argv[0]); return 2; }
        }
        return CaptureImage(argv[2],argv[3],Name,Boot,Portable || Install,Install);
    }
    PrintUsage(argv[0]);
    return 2;
}
