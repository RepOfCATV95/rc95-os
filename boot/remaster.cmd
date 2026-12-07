::
:: PROJECT:     ReactOS ISO Remastering Script
:: LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
:: PURPOSE:     Allows easy remastering of customized ReactOS ISO images.
::              Based on the boot/boot_images.cmake script in the ReactOS
::              source tree. Requires a MKISOFS-compatible utility.
:: COPYRIGHT:   Copyright 2023-2025 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
::

@echo off
:: title ReactOS ISO Remastering Script

setlocal enabledelayedexpansion

::
:: Customizable settings
::
:: ISO image identifier names
set ISO_MANUFACTURER="ReactOS Project"& :: For both the publisher and the preparer
set ISO_VOLNAME="ReactOS"&              :: For both the Volume ID and the Volume set ID

:: Image names of the MKISOFS and ISOHYBRID tools
set MKISOFS=MKISOFS.EXE
set ISOHYBRID=ISOHYBRID.EXE


::
:: Main script
::
cls
echo *******************************************************************************
echo *                                                                             *
echo *                       ReactOS ISO Remastering Script                        *
echo *                                                                             *
echo *******************************************************************************

:: Newline macro, see https://stackoverflow.com/a/6379940
(set \n=^
%=Don't remove this line=%
)


:: Verify that we have access to a temporary directory.
:: See https://stackoverflow.com/a/21041546 for more details.
if defined TEMP ( if exist "%TEMP%\" goto :TEMP0 )
    if defined TMP ( if exist "%TMP%\" goto :TEMP1 )
        echo No temporary directory exists on your system.
        echo Please create one and assign it to the TEMP environment variable.
        echo.
        goto :Quit
    :TEMP1
    set "TEMP=%TMP%"
:TEMP0


:: Try to auto-locate MKISOFS and if not, prompt the user for a directory.
set TOOL_DIR=
set TOOL_PATH=
for /f "delims=" %%f in ('WHERE %MKISOFS% 2^>NUL') do (
    set "TOOL_DIR=%%~dpf" & if "!TOOL_DIR:~-1!"=="\" set "TOOL_DIR=!TOOL_DIR:~0,-1!"
    set "TOOL_PATH=%%f"
    goto :mkisofs_found
)
if not defined TOOL_PATH (
    set /p TOOL_DIR="Please enter the directory path where %MKISOFS% can be found:!\n!"
    echo.
    if "!TOOL_DIR:~-1!"=="\" set "TOOL_DIR=!TOOL_DIR:~0,-1!"
    set "TOOL_PATH=!TOOL_DIR!\%MKISOFS%"
)
:mkisofs_found
set "MKISOFS=%TOOL_PATH%"


set /p INPUT_DIR="Please enter the path of the directory tree to image into the ISO:!\n!"
set /p OUTPUT_ISO="Please enter the file path of the ISO image that will be created:!\n!"


:: Retrieve the RC95LDR boot files from the ISO tree
set hybrid_mbr_file=loader/rc95ldr-hybrid-mbr.bin
set etfsboot_file=loader/etfsboot.com
set ISOBOOT_PATH=%etfsboot_file%
set efisys_file=loader/efisys.bin


:: Enable (U)EFI boot support if possible: check the
:: presence of %efisys_file% in the ISO directory tree.
:: NOTE: Convert forward to backslashes.
::ISO_EFI_BOOT_PARAMS
set ISO_BOOT_EFI_OPTIONS=
if exist "%INPUT_DIR%\%efisys_file:/=\%" (
    set "ISO_BOOT_EFI_OPTIONS=-eltorito-alt-boot -eltorito-platform efi -eltorito-boot %efisys_file% -no-emul-boot"
)

:: Summary of the boot files.
echo ISO boot file: '%ISOBOOT_PATH%'
if defined ISO_BOOT_EFI_OPTIONS (
    echo EFI boot file: '%efisys_file%'
)


set DUPLICATES_ONCE=
CHOICE /c YN /n /m "Do you want to store duplicated files only once (reduces the size!\n!of the ISO image) [Y,N]? "
if %ERRORLEVEL% equ 1 set DUPLICATES_ONCE=-duplicates-once


echo Creating the ISO image...

:: Create a mkisofs sort file to specify an explicit ordering for the boot files
:: to place them at the beginning of the image (makes ISO image analysis easier).
:: See mkisofs/schilytools/mkisofs/README.sort and boot/boot_images.cmake script
:: in the ReactOS source tree for more details.
:: https://stackoverflow.com/a/29635767
(
    ::echo ${CMAKE_CURRENT_BINARY_DIR}/empty/boot.catalog 4
    echo boot.catalog 4
    :: NOTE: Convert forward to backslashes.
echo %INPUT_DIR%\%etfsboot_file:/=\% 3
    echo %INPUT_DIR%\%efisys_file:/=\% 1
) > "%TEMP%\bootfiles.sort"

:: Finally, create the ISO image proper.
"%MKISOFS%" ^
    -o "%OUTPUT_ISO%" -iso-level 4 ^
    -publisher %ISO_MANUFACTURER% -preparer %ISO_MANUFACTURER% ^
    -volid %ISO_VOLNAME% -volset %ISO_VOLNAME% ^
    -eltorito-boot %ISOBOOT_PATH% -no-emul-boot -boot-load-size 4 ^
    %ISO_BOOT_EFI_OPTIONS% ^
    -hide boot.catalog -sort "%TEMP%\bootfiles.sort" ^
    %DUPLICATES_ONCE% -no-cache-inodes "%INPUT_DIR%"
:: -graft-points -path-list "some/directory/iso_image.lst"

if errorlevel 1 (
del "%TEMP%\bootfiles.sort"
    echo An error %ERRORLEVEL% happened while creating the ISO image "%OUTPUT_ISO%".
    goto :Quit
) else (
del "%TEMP%\bootfiles.sort"
    echo The ISO image "%OUTPUT_ISO%" has been successfully created.
)


:: Check whether ISOHYBRID is also available and if so, propose to post-process
:: the generated ISO image to allow hybrid booting as a CD-ROM or as a hard disk.
set TOOL_PATH=
for /f "delims=" %%f in ('WHERE "%TOOL_DIR%":%ISOHYBRID% 2^>NUL') do (
    set "TOOL_PATH=%%f" & goto :isohybrid_found)
if not defined TOOL_PATH (
    for /f "delims=" %%f in ('WHERE %ISOHYBRID% 2^>NUL') do (
        set "TOOL_PATH=%%f"
        goto :isohybrid_found
    )
    if not defined TOOL_PATH (
        echo %ISOHYBRID% patching skipped.
        goto :Success
    )
)
:isohybrid_found
set "ISOHYBRID=%TOOL_PATH%"


CHOICE /c YN /n /m "Do you want to post-process the ISO image to allow hybrid booting!\n!as a CD-ROM or as a hard disk [Y,N]? "
if %ERRORLEVEL% neq 1 goto :Success

echo Patching the ISO image...

:: NOTE: Convert forward to backslashes.
"%ISOHYBRID%" -b %INPUT_DIR%\%hybrid_mbr_file:/=\% -t 0x96 "%OUTPUT_ISO%"

if errorlevel 1 (
    echo An error %ERRORLEVEL% happened while patching the ISO image "%OUTPUT_ISO%".
    goto :Quit
)
:: else (
::     echo The ISO image "%OUTPUT_ISO%" has been successfully patched.
:: )
:: echo.


:Success
echo Success^^!
:Quit
endlocal
echo Press any key to quit...
pause > NUL
exit /b
