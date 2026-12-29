@echo off
rem Natives Testprogramm bauen: Dateisystem, Images und Dienstlogik ohne Treiber, ohne echtes Laufwerk.
rem   tests\native\build.bat [Quellordner] [Name]   -> build\test-native\<Name>\rdbtests.exe
rem Quellordner = Ordner, der src\ enthaelt (Standard: dieses Projekt; ein alter Stand dient dem Vorher-Vergleich).
setlocal
set "HERE=%~dp0"
for %%i in ("%HERE%..\..") do set "ROOT=%%~fi"
set "SRC=%ROOT%"
if not "%~1"=="" set "SRC=%~f1"
set "NAME=aktuell"
if not "%~2"=="" set "NAME=%~2"
set "OUT=%ROOT%\build\test-native\%NAME%"
set "DEFS="
if not "%~3"=="" set "DEFS=%~3"
if /i not "%SRC%"=="%ROOT%" set "DEFS=%DEFS% /DRDB_BASELINE"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "WINFSP=C:\Program Files (x86)\WinFsp"
if not exist "%OUT%\obj" mkdir "%OUT%\obj"
rem LZ4 und zstd immer aus dem geprueften Quellordner und vollstaendig neu, wie in build.bat
if exist "%OUT%\zobj" rmdir /s /q "%OUT%\zobj"
mkdir "%OUT%\zobj" || exit /b 1
cl /nologo /c /O2 /W1 /MT /MP /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /Fo"%OUT%\zobj\\" "%SRC%\src\third_party\lz4\lz4.c" "%SRC%\src\third_party\lz4\lz4hc.c" ^
   "%SRC%\src\third_party\zstd\common\*.c" "%SRC%\src\third_party\zstd\compress\*.c" "%SRC%\src\third_party\zstd\decompress\*.c" || exit /b 1
set "CFLAGS=/nologo /std:c++20 /O2 /EHsc /W3 /MT /MP /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /Zc:__cplusplus /Zi /DWINFSP_DLL_INTERNAL %DEFS%"
cl %CFLAGS% /c /I"%WINFSP%\inc" /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" "%HERE%hooks.cpp" "%HERE%fakefsp.cpp" || exit /b 1
rc /nologo /fo "%OUT%\obj\gui.res" "%SRC%\src\gui\gui.rc" || exit /b 1
set "TESTS="
for %%f in ("%HERE%t_*.cpp") do call set "TESTS=%%TESTS%% "%%f""
cl %CFLAGS% /I"%WINFSP%\inc" /I"%SRC%\src" /I"%HERE%." /FI"%HERE%hooks.h" /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\\" /Fe"%OUT%\rdbtests.exe" ^
   "%HERE%harness.cpp" "%HERE%fakedefender.cpp" "%HERE%fakewin.cpp" "%SRC%\src\gui\lang.cpp" %TESTS% ^
   "%SRC%\src\svc\ramfs.cpp" "%SRC%\src\svc\image.cpp" "%SRC%\src\svc\import.cpp" "%SRC%\src\svc\host.cpp" "%SRC%\src\svc\shares.cpp" "%SRC%\src\common\common.cpp" ^
   "%OUT%\obj\hooks.obj" "%OUT%\obj\fakefsp.obj" "%OUT%\obj\gui.res" "%OUT%\zobj\*.obj" ^
   /link /SUBSYSTEM:CONSOLE /MACHINE:X64 /DEBUG /PDB:"%OUT%\rdbtests.pdb" advapi32.lib cabinet.lib user32.lib ole32.lib shell32.lib netapi32.lib ^
   gdi32.lib comctl32.lib comdlg32.lib shlwapi.lib uxtheme.lib dwmapi.lib uuid.lib || exit /b 1
echo TESTBUILD OK: %OUT%\rdbtests.exe
