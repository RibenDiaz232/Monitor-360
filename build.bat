@echo off
setlocal
echo === Building Monitor 360 v1.0.0 (MSYS2 UCRT64) ===

set "MSYS_BASH=C:\msys64\usr\bin\bash.exe"
if not exist "%MSYS_BASH%" (
    echo [ERROR] MSYS2 not found at C:\msys64\usr\bin\bash.exe
    exit /b 1
)

"%MSYS_BASH%" -lc "export PATH=/ucrt64/bin:$PATH && cd \"$(cygpath -u '%~dp0')\" && windres --use-temp-file Monitor360.rc -O coff -o Monitor360_res.o && g++ -std=c++17 -O2 -Wall -Wextra -mwindows main.cpp Monitor360_res.o -o Monitor360.exe -lavformat -lavcodec -lswresample -lavutil -lole32 -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -lshell32 -ld2d1 -ldwrite"
if errorlevel 1 (
    echo [ERROR] C++ build failed.
    exit /b 1
)

where dotnet >nul 2>nul
if %errorlevel%==0 (
    if exist "C:\Program Files\VoidX\Cavernize\Cavern.dll" (
        echo === Building CavernCli (.NET 8) ===
        dotnet build CavernCli\CavernCli.csproj -c Release -o .
    ) else (
        echo [INFO] Cavern.dll not found at default Cavernize path; skipped CavernCli build.
    )
)

echo === Build finished successfully ===
endlocal
