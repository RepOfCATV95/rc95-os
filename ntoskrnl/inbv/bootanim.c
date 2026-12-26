/*
 * PROJECT:     RC95-OS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boot Theme & Animation
 * COPYRIGHT:   Copyright 2007 Alex Ionescu (alex.ionescu@reactos.org)
 *              Copyright 2007 Hervé Poussineau (hpoussin@reactos.org)
 *              Copyright 2012-2022 Hermès Bélusca-Maïto
 *              Copyright 2017-2018 Stanislav Motylkov
 *              Copyright 2019-2020 Yaroslav Kibysh
 *              Copyright 1997-2028 Republic of CATV 95 (catv95@gmail.com)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#include "inbv/logo.h"
#include "../bgk/include/bgfx.h"

/* GLOBALS *******************************************************************/
/*
 * Enable this define when Inbv will support rotating progress bar.
 */
#define INBV_ROTBAR_IMPLEMENTED

extern ULONG ProgressBarLeft, ProgressBarTop;
extern BOOLEAN ShowProgressBar;

#ifdef INBV_ROTBAR_IMPLEMENTED

static KDPC BootAnimDpc;
static KTIMER BootAnimTimer;
static BOOLEAN BootAnimInitialized;
static BOOLEAN BootAnimActive;

// These are variables being renamed from Windows 2000 counterparts
static ULONG AnimBasePosX;
static ULONG AnimBasePosY;
static ULONG AnimBaseWidth;
static ULONG AnimBaseHeight;
static ULONG AnimBaseHalfWidth;
static ULONG AnimBaseProgress;
static ULONG InTextMode;
static UCHAR RotLineBuffer[3200];
static BOOLEAN Haxor = FALSE; // shows ReactOS 0.2.x boot screen if true
static BOOLEAN HiberHaxor = FALSE;

#endif // INBV_ROTBAR_IMPLEMENTED

/* FUNCTIONS *****************************************************************/

CODE_SEG("INIT")
BOOLEAN
NTAPI
BootAnimInitialize(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ ULONG Count)
{
#if 0
    ULONG i;

    /* Quit if we're already installed */
    if (InbvBootDriverInstalled) return TRUE;

    /* Find bitmap resources in the kernel */
    ResourceCount = min(Count, RTL_NUMBER_OF(ResourceList) - 1);
    for (i = 1; i <= ResourceCount; i++)
    {
        /* Do the lookup */
        ResourceList[i] = FindBitmapResource(LoaderBlock, i);
    }

    /* Set the progress bar ranges */
    InbvSetProgressBarSubset(0, 100);
#endif

    /* Return install state */
    return TRUE;
}

static
VOID
DrawProgressBars(
    _In_ ULONG   SubPercentTimes100,
    _In_ BOOLEAN InROS,
	_In_ ULONG   FillCount
)
{
    UCHAR PBColor;
    int i;
    if ( InROS && !InTextMode )
    {
        /* Set PBColor to white for ReactOS 0.2.x boot screen */
        PBColor = BV_COLOR_WHITE;

        /* If 0%, draw also the left round corner */
        if (SubPercentTimes100 <= 10*100)
        {
            VidSolidColorFill(ProgressBarLeft - 6,
                              ProgressBarTop + 6,
                              ProgressBarLeft - 6,
                              ProgressBarTop - 6 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft - 5,
                              ProgressBarTop + 4,
                              ProgressBarLeft - 5,
                              ProgressBarTop - 4 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft - 4,
                              ProgressBarTop + 3,
                              ProgressBarLeft - 4,
                              ProgressBarTop - 3 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft - 3,
                              ProgressBarTop + 2 ,
                              ProgressBarLeft - 3,
                              ProgressBarTop - 2 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft - 2,
                              ProgressBarTop + 1,
                              ProgressBarLeft - 2,
                              ProgressBarTop - 1 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft - 1,
                              ProgressBarTop + 1,
                              ProgressBarLeft - 1,
                              ProgressBarTop - 1 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);
        }

        /* Fill the progress bar */
        VidSolidColorFill(ProgressBarLeft,
                          ProgressBarTop,
                          ProgressBarLeft + FillCount,
                          ProgressBarTop + VID_PROGRESS_BAR_ROS_HEIGHT,
                          PBColor);

        /* If 100%, draw also the right round corner */
        if (SubPercentTimes100 >= 100*100)
        {
            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 1,
                              ProgressBarTop + 1,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 1,
                              ProgressBarTop - 1 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 2,
                              ProgressBarTop + 1,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 2,
                              ProgressBarTop - 1 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 3,
                              ProgressBarTop + 2 ,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 3,
                              ProgressBarTop - 2 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 4,
                              ProgressBarTop + 3,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 4,
                              ProgressBarTop - 3 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 5,
                              ProgressBarTop + 4,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 5,
                              ProgressBarTop - 4 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);

            VidSolidColorFill(ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 6,
                              ProgressBarTop + 6,
                              ProgressBarLeft + VID_PROGRESS_BAR_ROS_WIDTH + 6,
                              ProgressBarTop - 6 + VID_PROGRESS_BAR_ROS_HEIGHT,
                              PBColor);
        }
    }
    else
    {
        if ( InTextMode )
        {
            /* Set PBColor for /SOS boot screen */
			PBColor = BV_COLOR_LIGHT_BLUE;
        }
        else
        {
            /* Set PBColor depending on different architecture */
            if (SharedUserData->NtProductType == NtProductWinNt)
            {
#if defined(_M_AMD64) || defined(_M_X64) || defined(_M_ARM64)
                PBColor = BV_COLOR_LIGHT_GREEN;
#else
                PBColor = BV_COLOR_RED;
#endif
            }
            else
            {
#if defined(_M_AMD64) || defined(_M_X64) || defined(_M_ARM64)
                PBColor = BV_COLOR_YELLOW;
#else
                PBColor = BV_COLOR_RED;
#endif
            }
        }
        for (i=0;i<FillCount;i++)
        {
            /* Fill the progress bar */
            VidSolidColorFill(ProgressBarLeft + (i * VID_PROGRESS_BAR_EXTRA_WIDTH),
                              ProgressBarTop,
                              ProgressBarLeft + ((i + 1) * VID_PROGRESS_BAR_EXTRA_WIDTH) - 2,
                              ProgressBarTop + VID_PROGRESS_BAR_GEN_HEIGHT,
                              PBColor);
        }
    }
}

/**
 * @brief
 * Ticks the progress bar. Used by InbvUpdateProgressBar() and related.
 *
 * @param[in]   SubPercentTimes100
 * The progress percentage, scaled up by 100.
 *
 * @return None.
 **/
VOID
NTAPI
BootAnimTickProgressBar(
    _In_ ULONG SubPercentTimes100)
{
    ULONG FillCount;

    /* Make sure the progress bar is enabled, that we own and are installed */
    ASSERT(ShowProgressBar &&
           InbvBootDriverInstalled &&
           (InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED));

    /* Compute fill count */
    if ( Haxor )
    {
        /* Acquire the lock */
        InbvAcquireLock();

        FillCount = VID_PROGRESS_BAR_ROS_SIZE * SubPercentTimes100 / (100 * 100);
        DrawProgressBars(SubPercentTimes100, TRUE, FillCount);

        /* Release the lock */
        InbvReleaseLock();
    }
    else
    {
        /* Acquire the lock */
        InbvAcquireLock();

        FillCount = VID_PROGRESS_BAR_EXTRA_SIZE * SubPercentTimes100 / (100 * 100);
        DrawProgressBars(SubPercentTimes100, FALSE, FillCount);

        /* Release the lock */
        InbvReleaseLock();
    }   
}

#ifdef INBV_ROTBAR_IMPLEMENTED
static
VOID
NTAPI
InbvRotationThread(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_ PVOID SystemArgument1,
    _In_ PVOID SystemArgument2
)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    InbvAcquireLock();
    if (BootAnimActive &&
        InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED)
    {
        /* Left side of bar */
        InbvBufferToScreenBlt(RotLineBuffer,
                              AnimBasePosX + AnimBaseProgress,
                              AnimBasePosY,
                              AnimBaseWidth - AnimBaseProgress,
                              AnimBaseHeight,
                              AnimBaseHalfWidth);

        /* Right side of bar (the first frame has no right side). */
        if (AnimBaseProgress != 0)
        {
            InbvBufferToScreenBlt(RotLineBuffer + ((AnimBaseWidth - AnimBaseProgress) >> 1),
                                  AnimBasePosX,
                                  AnimBasePosY,
                                  AnimBaseProgress,
                                  AnimBaseHeight,
                                  AnimBaseHalfWidth);
        }

        /* Increment the anim index */
        AnimBaseProgress+=4;
        if (AnimBaseProgress>=AnimBaseWidth)
            AnimBaseProgress=0;
    }
    else
    {
        BootAnimActive = FALSE;
        KeCancelTimer(&BootAnimTimer);
    }
    InbvReleaseLock();
}

/* Do not reinitialize a timer or DPC that may still be queued. */
static VOID
StopBootAnimation(VOID)
{
    if (!BootAnimInitialized) return;

    InbvAcquireLock();
    BootAnimActive = FALSE;
    KeCancelTimer(&BootAnimTimer);
    KeRemoveQueueDpc(&BootAnimDpc);
    InbvReleaseLock();
}
#endif // INBV_ROTBAR_IMPLEMENTED

static
VOID
NTAPI
DisplayFilter(
    _Inout_ PCSTR* String)
{
    /* Ignore the initial AUTOCHK polling dots until real text arrives. */
    if (strcmp(*String, ".") == 0)
        *String = "";

    if (**String && KeGetCurrentIrql() <= DISPATCH_LEVEL)
    {
        InbvInstallDisplayStringFilter(NULL);
        if (Haxor)
            Haxor = FALSE;
        DisplayBootBitmap(TRUE);
    }
}

/* May be called by NtDisplayString after INIT sections are discarded. */
VOID
NTAPI
DisplayBootBitmap(
    _In_ BOOLEAN TextMode)
{
    PUCHAR Header = NULL;
    PUCHAR Screen = NULL;
    static BOOLEAN FirstCall = TRUE;
#ifdef INBV_ROTBAR_IMPLEMENTED
    LARGE_INTEGER DueTime;
#endif

    if (!InbvBootDriverInstalled ||
        InbvGetDisplayState() != INBV_DISPLAY_STATE_OWNED)
        return;

#ifdef INBV_ROTBAR_IMPLEMENTED
    StopBootAnimation();
#endif

    if (TextMode)
    {
        InbvInstallDisplayStringFilter(NULL);
        InTextMode = TRUE;
        if ( Haxor )
            Haxor = FALSE;

        /* Is the boot driver installed? */
        if (!InbvBootDriverInstalled) return;

        /* Emulate Windows 2000-styled design of text-mode boot screen */
        InbvSetTextColor(BV_COLOR_WHITE);
        InbvSolidColorFill(0,0, SCREEN_WIDTH-1, SCREEN_HEIGHT-1, BV_COLOR_BLACK);
        InbvSolidColorFill(ROTATION_BAR_TEXTMODE_OFFSET, VID_FOOTER_BG_TOP, VID_BOTTOM_BOX_WIDTH, VID_BOTTOM_BOX_HEIGHT, BV_COLOR_LIGHT_RED);

        if (SharedUserData->NtProductType == NtProductWinNt)
        {
            /* Professional - Get resources */
            Header = InbvGetResourceAddress(IDB_PROFESSIONAL_HEADER);
        }
        else
        {
            /* Server - Get resources */
            Header = InbvGetResourceAddress(IDB_SERVER_HEADER);
        }

        /* Set the scrolling region */
        InbvSetScrollRegion(VID_SCROLL_AREA_LEFT,VID_SCROLL_AREA_TOP,
                            VID_SCROLL_AREA_RIGHT,VID_SCROLL_AREA_BOTTOM);

        /* Set the progress bar coordinates */
        InbvSetProgressBarCoordinates(VID_PROGRESS_BAR_TEXT_LEFT,
                                      VID_PROGRESS_BAR_TEXT_TOP);

        /* Make sure we have an AUTOCHK bitmap */
        if (Header)
        {
            /* BitBlt this bitmap on the screen */
            InbvBitBlt(Header,0,0);
        }

#ifdef INBV_ROTBAR_IMPLEMENTED
        /* Set animation offsets */
        AnimBasePosX      =  ROTATION_BAR_TEXTMODE_OFFSET;
        AnimBasePosY      =  ROTATION_BAR_TEXTMODE_HEIGHT;
        AnimBaseWidth     =  ROTATION_BAR_TEXTMODE_WIDTH;
        AnimBaseHeight    =  ROTATION_BAR_TEXTMODE_SIZE;
        AnimBaseHalfWidth =  ROTATION_BAR_GEN_HALFER;
#endif

        /* Draw four blocks of color representing the progress bar if kernel transitions directly into verbose boot screen */
        if ( FirstCall )
        {
            /* Fill the color blocks representing the progress bar */
            InbvSolidColorFill(237,443,401,443,BV_COLOR_BLUE);
            InbvSolidColorFill(237,454,401,454,BV_COLOR_WHITE);
            InbvSolidColorFill(237,443,237,454,BV_COLOR_BLUE);
            InbvSolidColorFill(401,443,401,454,BV_COLOR_WHITE);
        }
    }
    else
    {
        InTextMode = FALSE;

        /* Is the boot driver installed? */
        if (!InbvBootDriverInstalled) return;

        /* Fill the screen with shade of blue color before drawing the boot screen */
        InbvSolidColorFill(0,0,SCREEN_WIDTH-1,SCREEN_HEIGHT-1,BV_COLOR_GREEN);

        if (ExVerifySuite(EmbeddedNT))
            Haxor = TRUE;
        else
            Haxor = FALSE;

        if (Haxor)
        {
            /* Load the embedded edition boot screen */
            Screen = InbvGetResourceAddress(IDB_BOOT_SCREEN_POWERED);

            /* Set progress bar coordinates */
            InbvSetProgressBarCoordinates(VID_PROGRESS_BAR_NORMAL_ROS_LEFT,
                                          VID_PROGRESS_BAR_NORMAL_ROS_TOP);
        }
        else
        {
            /* Load the client/server boot screen */
            if (SharedUserData->NtProductType == NtProductWinNt)
                Screen = InbvGetResourceAddress(IDB_BOOT_SCREEN);
            else
                Screen = InbvGetResourceAddress(IDB_BOOT_SCREEN_SERVER);

            /* Set progress bar coordinates */
            InbvSetProgressBarCoordinates(VID_PROGRESS_BAR_NORMAL_LEFT,
                                          VID_PROGRESS_BAR_NORMAL_TOP);
        }

        /* Make sure we have a logo */
        if (Screen)
        {
            /* Draw a bitmap */
            InbvBitBlt(Screen,0,0);
        }

#ifdef INBV_ROTBAR_IMPLEMENTED
        if ( Haxor )
        {
            /* Set animation offsets */
            AnimBasePosX      =  ROTATION_BAR_NORMAL_ROS_OFFSET;
            AnimBasePosY      =  ROTATION_BAR_NORMAL_ROS_HEIGHT;
            AnimBaseWidth     =  ROTATION_BAR_NORMAL_ROS_WIDTH;
            AnimBaseHeight    =  ROTATION_BAR_NORMAL_ROS_SIZE;
            AnimBaseHalfWidth =  ROTATION_BAR_GEN_HALFER;
        }
        else
        {
            /* Set animation offsets */
            AnimBasePosX      =  ROTATION_BAR_NORMAL_OFFSET;
            AnimBasePosY      =  ROTATION_BAR_NORMAL_HEIGHT;
            AnimBaseWidth     =  ROTATION_BAR_NORMAL_WIDTH;
            AnimBaseHeight    =  ROTATION_BAR_NORMAL_SIZE;
            AnimBaseHalfWidth =  ROTATION_BAR_GEN_HALFER;
	    }
#endif

        /* Set filter which will draw text display if needed */
        InbvInstallDisplayStringFilter(DisplayFilter);
    }

#ifdef INBV_ROTBAR_IMPLEMENTED
    /* Capture the new strip before allowing the DPC to draw again. */
    InbvAcquireLock();
    if (InbvGetDisplayState() == INBV_DISPLAY_STATE_OWNED &&
        AnimBasePosX + AnimBaseWidth <= SCREEN_WIDTH &&
        AnimBasePosY + AnimBaseHeight <= SCREEN_HEIGHT &&
        AnimBaseHalfWidth * AnimBaseHeight <= sizeof(RotLineBuffer))
    {
        AnimBaseProgress = 0;
        InbvScreenToBufferBlt(RotLineBuffer,
                              AnimBasePosX,
                              AnimBasePosY,
                              AnimBaseWidth,
                              AnimBaseHeight,
                              AnimBaseHalfWidth);
        if (!BootAnimInitialized)
        {
            KeInitializeDpc(&BootAnimDpc, InbvRotationThread, NULL);
            KeInitializeTimer(&BootAnimTimer);
            BootAnimInitialized = TRUE;
        }
        DueTime.QuadPart = -50 * 10000LL;
        BootAnimActive = TRUE;
        KeSetTimerEx(&BootAnimTimer, DueTime, 50, &BootAnimDpc);
    }
    InbvReleaseLock();
#endif
    FirstCall = FALSE;
}

CODE_SEG("INIT")
VOID
NTAPI
FinalizeBootLogo(VOID)
{
    if (BGFXGraphicsActive)
    {
        KillBGFXEngine();
        return;
    }
}

VOID
NTAPI
DisplayHibernationScreen(VOID)
{
    UCHAR PBColor;
    PUCHAR Logo1, Logo2;

#ifdef INBV_ROTBAR_IMPLEMENTED
    StopBootAnimation();
#endif
    InbvInstallDisplayStringFilter(NULL);

    /* Turn off the flag first */
    if ( Haxor )
        Haxor = FALSE;
    
    /* Setup the hibernating screen progress bar */
    if ( !HiberHaxor )
        HiberHaxor = TRUE;

    if (InbvBootDriverInstalled)
    {
        /* Assign a color */
        PBColor = BV_COLOR_DARK_GRAY;

        /* Acquire ownership and reset the display */
        InbvAcquireDisplayOwnership();
        InbvResetDisplay();

        /* Enable the strings */
        InbvEnableDisplayString(TRUE);

        /* Fill entire screen with background color */
        InbvSolidColorFill(0, 0, SCREEN_WIDTH - 1, SCREEN_HEIGHT - 1, PBColor);

        /* Display shutdown logo and hibernating status message */
        Logo1 = InbvGetResourceAddress(IDB_HIBERNATE_BAR);
        if (SharedUserData->NtProductType == NtProductWinNt)
        {
            /* Professional */
            Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_PRO);
        }
        else
        {
            /* Server */
            Logo2 = InbvGetResourceAddress(IDB_SHUTDOWN_LOGO_SERVER);
        }

        /* Draw the logo and hibernating message at the center of the screen */
        if ((Logo1) && (Logo2))
        {
            InbvBitBlt(Logo1, VID_SHUTDOWN_MSG_LEFT, VID_SHUTDOWN_MSG_TOP);
            InbvBitBlt(Logo2, VID_SHUTDOWN_LOGO_LEFT, VID_SHUTDOWN_LOGO_TOP);
        }
    }
    else
    {
        /* Assign a color */
        PBColor = BV_COLOR_BLUE;

        InbvResetDisplay();
        InbvEnableDisplayString(TRUE);
        
        /* Begin the screen by adding title and extra line */
        InbvDisplayString("REPUBLIC OF CATV 95\r\n\r\n");
    }
    
    InbvSetProgressBarSubset(0,100);
    InbvSetProgressBarCoordinates(HIBER_PROGRESS_BAR_WIDTH,
                                  HIBER_PROGRESS_BAR_HEIGHT);
}