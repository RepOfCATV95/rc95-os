/*
 * PROJECT:    RC95-OS Setup tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Host regression tests for the restricted XML answer schema
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/rc95unattend.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define OPEN "<unattend xmlns=\"" RC95_ANSWER_NAMESPACE "\">"
#define CLOSE "</unattend>"
#define MBR "<Enabled>1</Enabled><DiskStyle>MBR</DiskStyle><MbrSignature>1234abcd</MbrSignature>"
#define GEO "<PartitionOffset>1048576</PartitionOffset><PartitionLength>1073741824</PartitionLength>"
#define GPT "<Enabled>1</Enabled><DiskStyle>GPT</DiskStyle><DiskGuid>12345678-1234-1234-1234-123456789abc</DiskGuid><PartitionGuid>abcdef01-2345-6789-abcd-ef0123456789</PartitionGuid>"
#define TEST(S) Rc95ParseAnswer(S, sizeof(S)-1, &Answer)

int main(int argc, char **argv)
{
    RC95_ANSWER Answer, Before;
    assert(TEST(OPEN "<Enabled>0</Enabled>" CLOSE) && !Answer.Enabled);
    assert(TEST(OPEN MBR GEO "<ImageIndex>2</ImageIndex><FormatPartition>1</FormatPartition><FileSystem>NTFS</FileSystem><FullName>A &amp; B</FullName>" CLOSE));
    assert(Answer.DiskStyle == 1 && Answer.MbrSignature == 0x1234abcd &&
           Answer.PartitionOffset == 1048576 && Answer.PartitionLength == 1073741824 &&
           Answer.ImageIndex == 2 && Answer.FormatPartition == 1 && Answer.FileSystem == 2 &&
           !strcmp(Answer.FullName, "A & B"));
    assert(TEST(OPEN GPT GEO CLOSE) && Answer.DiskStyle == 2 && Answer.DiskGuid[0] == 0x12);
    Before = Answer;
    assert(!TEST(OPEN MBR CLOSE));
    assert(!memcmp(&Before, &Answer, sizeof(Answer)));
    assert(!TEST(OPEN MBR GEO "<MbrSignature>00000001</MbrSignature>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<FormatPartition>1</FormatPartition>" CLOSE));
    assert(!TEST(OPEN MBR "<PartitionOffset>9223372036854775807</PartitionOffset><PartitionLength>1</PartitionLength>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<ImageIndex>4294967296</ImageIndex>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<ImageIndex>0</ImageIndex>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<InstallationDirectory>..</InstallationDirectory>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<FullName>&xxe;</FullName>" CLOSE));
    assert(!TEST("<!DOCTYPE unattend [<!ENTITY xxe SYSTEM 'file:///x'>]>" OPEN MBR GEO CLOSE));
    assert(!TEST(OPEN MBR GEO "<Unknown>1</Unknown>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<ThemeFile>..\\bad.msstyles</ThemeFile>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<ThemeFile>&quot;bad.msstyles</ThemeFile>" CLOSE));
    assert(TEST(OPEN MBR GEO "<ThemeFile>Luna\\Luna.msstyles</ThemeFile>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<ComputerName>invalid name</ComputerName>" CLOSE));
    assert(!TEST(OPEN MBR GEO "<FullName>bad]]></FullName>" CLOSE));
    assert(!TEST(OPEN MBR GEO "</wrong>"));
    assert(!TEST(OPEN MBR GEO CLOSE "trailing"));
    assert(!TEST(OPEN "<Enabled>0</Enabled>\0" CLOSE));
    if (argc == 2)
    {
        unsigned char File[RC95_ANSWER_MAX_BYTES + 1];
        FILE *In = fopen(argv[1], "rb");
        size_t N;
        assert(In);
        N = fread(File, 1, sizeof(File), In);
        assert(!ferror(In));
        fclose(In);
        assert(Rc95ParseAnswer(File, N, &Answer) && !Answer.Enabled);
    }
    puts("RC95 answer XML tests passed");
    return 0;
}
