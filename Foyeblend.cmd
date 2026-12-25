@echo off
setlocal
set "BLENDER=%ProgramFiles(x86)%\Steam\steamapps\common\Blender\blender.exe"
set "FILE="
set "TOOLS="
for %%D in ("%~dp0." "%~dp0.." "%~dp0..\.." "%OneDrive%\Desktop" "%USERPROFILE%\OneDrive\Desktop" "%USERPROFILE%\Desktop") do (
  if not defined FILE if exist "%%~fD\Kevin_Main.blend" set "FILE=%%~fD\Kevin_Main.blend"
  for %%T in ("%%~fD\tools" "%%~fD\DX_FrameWork\tools" "%%~fD\DX_FrameWork\DX_FrameWork\tools") do (
    if not defined TOOLS if exist "%%~fT\dx_blender_panel.py" if exist "%%~fT\dx_clothing_tools.py" if exist "%%~fT\foyeblend.py" set "TOOLS=%%~fT"
  )
)
if /i "%~x1"==".blend" set "FILE=%~f1"
if not exist "%FILE%" (
  echo Kevin_Main.blend not found. Drag a .blend file onto Foyeblend.cmd.
  goto fail
)
if not defined TOOLS (
  echo Foyeblend scripts not found. Run Foyeblend.cmd from the project folder.
  goto fail
)
if not exist "%BLENDER%" (
  echo Blender not found at "%BLENDER%"
  goto fail
)
if /i "%~1"=="--check" (
  echo Scene: "%FILE%"
  echo Addon: "%TOOLS%"
  exit /b 0
)
start "" "%BLENDER%" --disable-autoexec "%FILE%" --python "%TOOLS%\dx_blender_panel.py" --python "%TOOLS%\dx_clothing_tools.py"
exit /b %errorlevel%
:fail
if /i not "%~1"=="--check" pause
exit /b 1
