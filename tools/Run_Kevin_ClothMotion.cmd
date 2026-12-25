@echo off
setlocal
cd /d "%~dp0.."
if not exist "assets\model\Kevin_ClothMotion.glb" (
  echo Export Kevin_ClothMotion.glb from DX Clothing first.
  pause
  exit /b 1
)
if not exist "..\x64\Debug\DX_FrameWork.exe" (
  echo Build the solution in Debug x64 first.
  pause
  exit /b 1
)
set "DX_GARMENT_PREVIEW=motion"
start "" "..\x64\Debug\DX_FrameWork.exe"
