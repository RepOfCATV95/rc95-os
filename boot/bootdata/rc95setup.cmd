@echo off
setlocal
for %%D in (C D E F G H I J K L M N O P Q R S T U V W X Y Z A B) do (
    if exist "%%D:\sources\install.wim" if exist "%%D:\sources\setup.exe" (
        start "" "%%D:\sources\setup.exe"
        exit /b 0
    )
)
echo RC95-OS installation media was not found.
echo Insert the installation media containing sources\install.wim and run Setup again.
pause
exit /b 1
