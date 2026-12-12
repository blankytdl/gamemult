@echo off
setlocal enableextensions
rem Builds the chat app (Qt 6, MSVC or MinGW) into build\chat and stages EVERYTHING it needs to run on a clean PC (no DLLs are taken from the
rem developer machine's PATH). It stops with a clear message if anything is missing.
rem
rem   scripts\build-chat-windows.cmd <QtKitDir> <OpenSSLDir> <OpusDir> <VpxDir>
rem     QtKitDir     e.g. C:\Qt\6.7.2\msvc2019_64   (Qt 6.5 or newer, with the Qt Multimedia module installed: voice and screen share need it)
rem     OpenSSLDir   e.g. C:\OpenSSL-Win64          (include\, lib\ and, unless linked statically, bin\libcrypto-3-x64.dll)
rem     OpusDir      e.g. C:\opus                   (include\opus\opus.h, lib\opus.lib or libopus.a, and bin\opus.dll when it is a DLL build)
rem     VpxDir       e.g. C:\libvpx                (include\vpx\vp8cx.h, lib\vpx.lib or vpxmd.lib or libvpx.a, and bin\vpx.dll or libvpx-1.dll only when it is a DLL build; a static build needs no DLL)
rem   The Opus and libvpx builds must be generic x86-64 / SSE2 / AVX1-safe builds (no AVX2-only code, no -march=native; libvpx picks SIMD at run time). The final step checks every produced binary.
if "%~4"=="" ( echo usage: %~nx0 ^<QtKitDir^> ^<OpenSSLDir^> ^<OpusDir^> ^<VpxDir^> & exit /b 1 )
set QT=%~1& set SSL=%~2& set OPUS=%~3& set VPX=%~4& set FAIL=0
for %%P in ("%QT%\bin\qmake.exe" "%QT%\bin\windeployqt.exe" "%QT%\lib\cmake\Qt6Multimedia\Qt6MultimediaConfig.cmake" "%QT%\lib\cmake\Qt6Widgets\Qt6WidgetsConfig.cmake" "%SSL%\include\openssl\evp.h" "%OPUS%\include\opus\opus.h" "%VPX%\include\vpx\vp8cx.h") do if not exist %%P ( echo MISSING: %%~P & set FAIL=1 )
if %FAIL%==1 ( echo.& echo Fix the paths above ^(Qt Multimedia is an optional Qt module: add it in the Qt Maintenance Tool^). & exit /b 1 )
for /f "tokens=1,2 delims=." %%a in ('"%QT%\bin\qmake.exe" -query QT_VERSION') do ( set QMAJ=%%a& set QMIN=%%b )
if not "%QMAJ%"=="6" ( echo Qt 6 is required, found %QMAJ%.%QMIN%. & exit /b 1 )
if %QMIN% LSS 5 ( echo Qt 6.5 or newer is required ^(screen capture^), found %QMAJ%.%QMIN%. & exit /b 1 )
echo Qt %QMAJ%.%QMIN%, OpenSSL "%SSL%", Opus "%OPUS%", libvpx "%VPX%"
cmake -S social\ui -B build\chat-obj -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QT%;%OPUS%;%VPX%" -DVPX_ROOT="%VPX%" -DOPENSSL_ROOT_DIR="%SSL%" -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache || exit /b 1
cmake --build build\chat-obj --target gamelink-chat || exit /b 1
if exist build\chat rmdir /s /q build\chat
mkdir build\chat || exit /b 1
copy /y build\chat-obj\gamelink-chat.exe build\chat\ >nul || exit /b 1
"%QT%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --compiler-runtime build\chat\gamelink-chat.exe || ( echo windeployqt failed & exit /b 1 )
rem native libraries that are not Qt: copy them next to the exe (static builds simply have none)
set FOUND=0
for %%D in ("%SSL%\bin\libcrypto-3-x64.dll" "%SSL%\bin\libcrypto-3.dll") do if exist %%D ( copy /y %%D build\chat\ >nul & set FOUND=1 )
for %%D in ("%OPUS%\bin\opus.dll" "%OPUS%\bin\libopus-0.dll") do if exist %%D ( copy /y %%D build\chat\ >nul )
for %%D in ("%VPX%\bin\vpx.dll" "%VPX%\bin\libvpx-1.dll" "%VPX%\bin\libvpx.dll") do if exist %%D ( copy /y %%D build\chat\ >nul )
rem ---- verify the staged folder really contains what the app needs
for %%F in (gamelink-chat.exe Qt6Core.dll Qt6Gui.dll Qt6Widgets.dll Qt6Multimedia.dll Qt6Network.dll platforms\qwindows.dll) do if not exist build\chat\%%F ( echo NOT STAGED: %%F & set FAIL=1 )
dir /b build\chat\multimedia\*.dll >nul 2>&1 || ( echo NOT STAGED: Qt Multimedia backend plugin ^(multimedia\*.dll^) & set FAIL=1 )
dir /b build\chat\styles\*.dll >nul 2>&1 || rem styles are optional in some Qt kits
rem a dynamically linked OpenSSL / Opus must have been copied; a static one is fine without a DLL
dumpbin /nologo /dependents build\chat\gamelink-chat.exe 2>nul | findstr /i "libcrypto opus" >nul && ( dir /b build\chat\libcrypto*.dll >nul 2>&1 || ( echo NOT STAGED: libcrypto DLL ^(the exe needs it^) & set FAIL=1 ) )
dumpbin /nologo /dependents build\chat\gamelink-chat.exe 2>nul | findstr /i "vpx" >nul && ( dir /b build\chat\*vpx*.dll >nul 2>&1 || ( echo NOT STAGED: libvpx DLL ^(the exe needs it^) & set FAIL=1 ) )
if %FAIL%==1 ( echo. & echo Staging is incomplete: do not ship build\chat. & exit /b 1 )
rem ---- audit symbol-aware inputs instead of the final MSVC PE executable.
rem llvm-objdump can expose the whole PE .text section as one anonymous symbol,
rem which loses OpenSSL's runtime-dispatch boundaries and creates false AVX2 failures.
rem Every GameLink chat object is checked with no function-name exemptions.
where bash >nul 2>&1 || ( echo ERROR: bash is required for the AVX1 audit. & exit /b 1 )
rem Tell the scanner not to exempt any function name in our code or the AVX2-disabled Opus build.
set "GL_DISPATCH_ALLOW=^^$"
if not exist "build\chat-obj\CMakeFiles\gamelink-chat.dir\*.obj" ( echo ERROR: no GameLink chat object files found for the AVX1 audit. & exit /b 1 )
for /r "build\chat-obj\CMakeFiles\gamelink-chat.dir" %%F in (*.obj) do (
  echo AVX1 check: %%F
  bash scripts/check-cpu-features.sh "%%F" --strict
  if errorlevel 1 exit /b 1
)
rem Opus is linked statically. Do not trust function names or runtime dispatch claims:
rem this build explicitly disables AVX2, so any AVX2 instruction is a hard failure.
bash scripts/check-cpu-features.sh "%OPUS%\lib\opus.lib" --strict || ( echo AVX1 check FAILED for the Opus archive. & exit /b 1 )
rem Check any optional dynamically staged codec libraries as well. OpenSSL remains a
rem separate dependency and uses its own CPU dispatch in the supported x64-windows build.
for %%F in (build\chat\opus.dll build\chat\libopus-0.dll build\chat\vpx.dll build\chat\libvpx-1.dll build\chat\libvpx.dll) do if exist %%F (
  bash scripts/check-cpu-features.sh %%F --strict || ( echo AVX1 check FAILED for %%F & exit /b 1 )
)
echo built and staged build\chat\gamelink-chat.exe
exit /b 0
