@echo off
setlocal
title Bendy Karaoke
set "SRC=%~dp0garrysmod\lua\bin"
if not exist "%SRC%\fhwords\ru.onnx" goto zipped
tasklist 2>nul | find "gmod" >nul
if not errorlevel 1 goto running
tasklist 2>nul | find "hl2.exe" >nul
if not errorlevel 1 goto running
set FOUND=
set STEAM=
for /f "tokens=2,*" %%A in ('reg query "HKCU\Software\Valve\Steam" /v SteamPath 2^>nul') do set "STEAM=%%B"
if not defined STEAM goto ask
set "STEAM=%STEAM:/=\%"
call :put "%STEAM%\steamapps\common\GarrysMod"
if not exist "%STEAM%\steamapps\libraryfolders.vdf" goto ask
for /f "usebackq tokens=1,*" %%A in ("%STEAM%\steamapps\libraryfolders.vdf") do if %%A=="path" call :lib %%B
:ask
if "%FOUND%"=="lost" goto end
if defined FOUND goto done
echo I couldn't find Garry's Mod by myself.
echo In Steam, right click Garry's Mod, Manage, Browse local files. Copy the folder's address from the top.
set GM=
set /p GM=Paste it here and press Enter: 
if not defined GM goto end
set "GM=%GM:"=%"
call :put "%GM%"
if not defined FOUND echo There is no Garry's Mod in that folder.
goto ask
:done
echo.
echo Done. Start Garry's Mod and host a game of Fazbear's Hunt.
echo To check it, type fh_bendy_status in the console. It should say yes two times.
goto end
:zipped
echo Please unzip the whole folder first, then start this file again from the unzipped folder.
goto end
:running
echo Garry's Mod is running. Close it first, then start this file again.
:end
echo.
pause
exit /b

:lib
call :put "%~1\steamapps\common\GarrysMod"
exit /b

:put
if defined FOUND exit /b
if not exist "%~1\garrysmod\gameinfo.txt" exit /b
echo Copying about 370 MB into %~1
echo Give it a moment...
if not exist "%~1\garrysmod\lua\bin\fhwords" mkdir "%~1\garrysmod\lua\bin\fhwords"
xcopy "%SRC%" "%~1\garrysmod\lua\bin" /E /I /Y /Q >nul
for %%F in (gmsv_fhwords_win64.dll gmsv_fhvoice_win64.dll gmsv_fhvoice_win32.dll fhwords\onnxruntime.dll fhwords\en.onnx fhwords\en.txt fhwords\ru.onnx fhwords\ru.txt) do if not exist "%~1\garrysmod\lua\bin\%%F" goto lost
echo Installed into %~1
set FOUND=1
exit /b
:lost
echo The files didn't stay in %~1\garrysmod\lua\bin
echo Your antivirus may have taken them away. Look there and allow them.
set FOUND=lost
exit /b
