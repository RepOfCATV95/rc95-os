@echo off
setlocal
set "RC95ARCH=%PROCESSOR_ARCHITECTURE%"
if /i "%RC95ARCH%"=="x86" set "RC95ARCH=i386"
for %%D in (C D E F G H I J K L M N O P Q R S T U V W X Y Z A B) do (
    if exist "%%D:\sources\install.wim" if exist "%%D:\sources\setup.exe" (
        start "" "%%D:\sources\setup.exe"
        exit /b 0
    )
    if exist "%%D:\sources\install.wim" if exist "%%D:\%RC95ARCH%\rc95sup.exe" (
        start "" "%%D:\%RC95ARCH%\rc95sup.exe"
        exit /b 0
    )
)
echo RC95-OS installation media was not found.
echo Insert the installation media containing sources\install.wim and run Setup again.
pause
exit /b 1
