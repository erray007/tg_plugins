@echo off
rem Runs every test in this folder and prints a RESULT line for each one.
rem Pass the NVGT folder as the first argument if it is not C:\nvgt.
setlocal
set "NVGT=%~1"
if "%NVGT%"=="" set "NVGT=C:\nvgt"
if not exist "%NVGT%\nvgt.exe" (
  echo Could not find "%NVGT%\nvgt.exe".
  echo Usage: run_all.cmd [path-to-nvgt-folder]
  exit /b 1
)
cd /d "%~dp0"
for %%f in (0*.nvgt 1*.nvgt) do (
  echo.
  echo ==================== %%f ====================
  "%NVGT%\nvgt.exe" -q "%%f"
)
echo.
echo All tests finished. Every RESULT line above should read "0 failed".
endlocal
