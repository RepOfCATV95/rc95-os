/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Text-mode screen and input regression tests
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 (catv95republic@proton.me)
 */
#include "rc95ldrtextui.h"
#include <stdio.h>
#include <string.h>

typedef struct _CAPTURE {
    char Buffer[8192];
    size_t Used;
    char History[16384];
    size_t HistoryUsed;
    unsigned Clears;
    uint32_t Keys[8];
    size_t KeyCount, KeyIndex;
} CAPTURE;

static RC95LDR_STATUS CaptureWrite(void *Context,const char *Text)
{
    CAPTURE *C=(CAPTURE*)Context;
    size_t N=strlen(Text);
    if(N>sizeof(C->Buffer)-C->Used-1 ||
       N>sizeof(C->History)-C->HistoryUsed-1)
        return Rc95LdrBufferTooSmall;
    memcpy(C->Buffer+C->Used,Text,N);
    C->Used+=N;C->Buffer[C->Used]=0;
    memcpy(C->History+C->HistoryUsed,Text,N);
    C->HistoryUsed+=N;C->History[C->HistoryUsed]=0;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS CaptureClear(void *Context)
{
    CAPTURE *C=(CAPTURE*)Context;
    C->Used=0;C->Buffer[0]=0;C->Clears++;
    return Rc95LdrSuccess;
}
static RC95LDR_STATUS CaptureReadKey(void *Context,uint32_t *Key)
{
    CAPTURE *C=(CAPTURE*)Context;
    if(!Key || C->KeyIndex>=C->KeyCount)return Rc95LdrIoError;
    *Key=C->Keys[C->KeyIndex++];
    return Rc95LdrSuccess;
}
/* Check exact geometry including both borders and the 50-cell interior.
 * This also catches accidental auto-wrap (a row must be shorter than 80). */
static int CheckProgress(const char *Buffer, const char *Operation,
                         const char *Percentage, size_t Filled)
{
    const char *Row, *End;
    size_t Index, Count;
    const size_t Left = 10u, Right = 69u, Track = 14u;
    Row = strstr(Buffer, "\r\n\r\n\r\n");
    if (!Row || strncmp(Buffer, RC95LDR_TEXTUI_HEADER,
                       strlen(RC95LDR_TEXTUI_HEADER)) != 0)
        return 0;
    Row += 6u;
    for (Index = 0; Index < 7u; ++Index) {
        End = strstr(Row, "\r\n");
        if (!End || End - Row != 70 ||
            Row[Left] != ((Index == 0 || Index == 6) ? '+' : '|') ||
            Row[Right] != Row[Left])
            return 0;
        for (Count = 0; Count < Left; ++Count)
            if (Row[Count] != ' ') return 0;
        if (Index == 1 &&
            (memcmp(Row + 11u + (58u - strlen(Operation)) / 2u,
                    Operation, strlen(Operation)) != 0))
            return 0;
        if (Index == 2 &&
            (memcmp(Row + 11u + (58u - strlen(Percentage)) / 2u,
                    Percentage, strlen(Percentage)) != 0))
            return 0;
        if (Index >= 3 && Index <= 5) {
            if (Row[Track] != (Index == 4 ? '|' : '+') ||
                Row[Track + 51u] != Row[Track])
                return 0;
            for (Count = 0; Count < 50u; ++Count)
                if (Row[Track + 1u + Count] !=
                    (Index == 4 ? (Count < Filled ? '#' : ' ') : '-'))
                    return 0;
        }
        Row = End + 2;
    }
    return *Row == '\0';
}

int main(void)
{
    CAPTURE C;
    RC95LDR_TEXTUI Ui;
    RC95LDR_TEXTUI_EXT Ext;
    size_t Action;
    const char *Items[]={"Windows 11","Windows 2000"};
    memset(&C,0,sizeof(C));memset(&Ui,0,sizeof(Ui));memset(&Ext,0,sizeof(Ext));
    Ui.StructureSize=sizeof(Ui);Ui.Version=RC95LDR_TEXTUI_VERSION;
    Ui.Context=&C;Ui.Write=CaptureWrite;Ui.Clear=CaptureClear;
    if(Rc95LdrTextUiClear(&Ui)!=Rc95LdrSuccess||C.Clears!=1)return 1;
    Ui.Clear=NULL;
    if(Rc95LdrTextUiClear(&Ui)!=Rc95LdrSuccess||C.Clears!=1)return 1;
    Ui.Clear=CaptureClear;
    if(Rc95LdrTextUiShowWelcome(&Ui,"Firmware text console")!=Rc95LdrSuccess||
       !strstr(C.Buffer,RC95LDR_TEXTUI_HEADER)||
       !strstr(C.Buffer,"Firmware text console"))return 1;
    if(Rc95LdrTextUiShowBootMenu(&Ui,"Select an operating system",
       Items,2,1,"Enter=boot")!=Rc95LdrSuccess||
       !strstr(C.Buffer,"> Windows 2000")||
       !strstr(C.Buffer,"Windows 11"))return 2;
    if(Rc95LdrTextUiShowProgress(&Ui,"Loading kernel")!=Rc95LdrSuccess||
       !strstr(C.Buffer,"Loading kernel")||
       !CheckProgress(C.Buffer,"Loading kernel","0%",0u))return 3;
    if(Rc95LdrTextUiUpdateProgress(&Ui,"Loading kernel",50u)!=Rc95LdrSuccess||
       !strstr(C.Buffer,"#########################                         |")||
       !CheckProgress(C.Buffer,"Loading kernel","50%",25u))return 3;
    if(Rc95LdrTextUiUpdateProgress(&Ui,"Loading kernel",100u)!=Rc95LdrSuccess||
       !strstr(C.Buffer,"##################################################")||
       !CheckProgress(C.Buffer,"Loading kernel","100%",50u))return 3;
    if(Rc95LdrTextUiUpdateProgress(&Ui,"Loading kernel",UINT32_MAX)!=Rc95LdrSuccess||
       !strstr(C.Buffer,"##################################################")||
       !CheckProgress(C.Buffer,"Loading kernel","100%",50u))return 3;
    if(Rc95LdrTextUiShowError(&Ui,"Architecture mismatch",
       "This loader cannot start the selected OS.",Rc95LdrUnsupported,
       0x1234u,"Choose a matching loader.")!=Rc95LdrSuccess||
       !strstr(C.Buffer,"Architecture mismatch")||
       !strstr(C.Buffer,"This loader cannot start the selected OS.")||
       !strstr(C.Buffer,"Required feature or platform operation is unsupported")||
       !strstr(C.Buffer,"Status code: 0x00000003")||
       !strstr(C.Buffer,"0x00001234"))return 4;
    if(Rc95LdrTextUiShowBcdError(&Ui,Rc95LdrNotFound,0xBCD00001u)!=Rc95LdrSuccess ||
       !strstr(C.Buffer,"Boot Configuration Data is missing") ||
       !strstr(C.Buffer,"\\EFI\\Microsoft\\Boot\\BCD"))return 5;
    if(Rc95LdrTextUiShowBcdError(&Ui,Rc95LdrCorruptData,0xBCD00002u)!=Rc95LdrSuccess ||
       !strstr(C.Buffer,"Boot Configuration Data is corrupt") ||
       !strstr(C.Buffer,"truncated, or internally inconsistent"))return 5;
    if(Rc95LdrTextUiShowBootMenu(&Ui,"Bad",Items,2,2,NULL)!=
       Rc95LdrInvalidParameter)return 5;
    Ext.StructureSize=sizeof(Ext);Ext.Version=RC95LDR_TEXTUI_EXT_VERSION;
    Ext.Context=&C;Ext.ReadKey=CaptureReadKey;
    C.Keys[0]=RC95LDR_TEXTUI_KEY_F8;
    C.Keys[1]=RC95LDR_TEXTUI_KEY_DOWN;
    C.Keys[2]=RC95LDR_TEXTUI_KEY_ENTER;
    C.KeyCount=3;C.KeyIndex=0;
    if(Rc95LdrTextUiRunHiberOptions(&Ui,&Ext,&Action)!=Rc95LdrSuccess ||
       Action!=RC95LDR_HIBER_ACTION_NORMAL_BOOT ||
       !strstr(C.History,"Resuming from hibernation") ||
       !strstr(C.History,"Start with normal boot (delete hibernation image)") ||
       !strstr(C.History,"Proceed with hibernation resume"))return 6;
    C.Keys[0]=RC95LDR_TEXTUI_KEY_SPACE;
    C.Keys[1]=RC95LDR_TEXTUI_KEY_ENTER;
    C.KeyCount=2;C.KeyIndex=0;
    if(Rc95LdrTextUiRunHiberOptions(&Ui,&Ext,&Action)!=Rc95LdrSuccess ||
       Action!=RC95LDR_HIBER_ACTION_RESUME)return 7;
    /* Escape from advanced options is a safe, explicit resume choice. */
    C.Keys[0]=RC95LDR_TEXTUI_KEY_F8;
    C.Keys[1]=RC95LDR_TEXTUI_KEY_ESCAPE;
    C.KeyCount=2;C.KeyIndex=0;
    if(Rc95LdrTextUiRunHiberOptions(&Ui,&Ext,&Action)!=Rc95LdrSuccess ||
       Action!=RC95LDR_HIBER_ACTION_RESUME)return 8;
    /* Enter on the initial screen proceeds directly with resume. */
    C.Keys[0]=RC95LDR_TEXTUI_KEY_ENTER;
    C.KeyCount=1;C.KeyIndex=0;
    if(Rc95LdrTextUiRunHiberOptions(&Ui,&Ext,&Action)!=Rc95LdrSuccess ||
       Action!=RC95LDR_HIBER_ACTION_RESUME)return 9;
    /* Input-provider failures propagate; no action is silently selected. */
    C.KeyCount=0;C.KeyIndex=0;Action=99u;
    if(Rc95LdrTextUiRunHiberOptions(&Ui,&Ext,&Action)!=Rc95LdrIoError ||
       Action!=99u)return 10;
    if(C.Clears!=19)return 11;
    if(Rc95LdrTextUiShowProgress(&Ui,NULL)!=Rc95LdrSuccess ||
       !CheckProgress(C.Buffer,RC95LDR_TEXTUI_STARTING,"0%",0u))return 12;
    if(Rc95LdrTextUiUpdateProgress(&Ui,"Boot\r\n\x1b" "stage",1u)!=Rc95LdrSuccess ||
       !CheckProgress(C.Buffer,"Boot   stage","1%",0u))return 13;
    if(Rc95LdrTextUiUpdateProgress(&Ui,
       "0123456789012345678901234567890123456789012345678901234567890123456789",99u)!=Rc95LdrSuccess ||
       !CheckProgress(C.Buffer,"0123456789012345678901234567890123456789012345678901234...","99%",49u))return 14;
    {
        uint32_t Mode=99;
        size_t Selected=99, I;
        Ext.DebugModeOutput=&Mode;
        memset(&C,0,sizeof(C));
        C.Keys[0]=RC95LDR_TEXTUI_KEY_F8;
        for(I=1;I<=4;++I)C.Keys[I]=RC95LDR_TEXTUI_KEY_DOWN;
        C.Keys[5]=RC95LDR_TEXTUI_KEY_ENTER;
        C.KeyCount=6;
        if(Rc95LdrTextUiRunBootMenu(&Ui,&Ext,"Select",Items,2,1,&Selected)!=Rc95LdrSuccess ||
           Selected!=1 || Mode!=RC95LDR_DEBUG_MODE_SERIAL)return 15;
        memset(&C,0,sizeof(C));
        C.Keys[0]=RC95LDR_TEXTUI_KEY_F8;
        C.Keys[1]=C.Keys[2]=C.Keys[3]=RC95LDR_TEXTUI_KEY_UP;
        C.Keys[4]=RC95LDR_TEXTUI_KEY_ENTER;
        C.KeyCount=5;
        if(Rc95LdrTextUiRunBootMenu(&Ui,&Ext,"Select",Items,2,0,&Selected)!=Rc95LdrSuccess ||
           Selected!=0 || Mode!=RC95LDR_DEBUG_MODE_SCREEN)return 16;
        memset(&C,0,sizeof(C));
        C.Keys[0]=RC95LDR_TEXTUI_KEY_ENTER;C.KeyCount=1;
        if(Rc95LdrTextUiRunBootMenu(&Ui,&Ext,"Select",Items,2,0,&Selected)!=Rc95LdrSuccess ||
           Mode!=RC95LDR_DEBUG_MODE_DEFAULT)return 17;
    }
    puts("RC95LDR text UI tests passed");
    return 0;
}
