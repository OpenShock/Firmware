@echo off
rem Puts an installer-registered ESP-IDF on this shell's environment (cmd.exe).
rem
rem     call scripts\idfenv.bat
rem
rem Exits with 1, with the environment untouched, when no ESP-IDF could be activated.
rem Also usable as a CLion toolchain "environment file", so every CMake profile sees ESP-IDF.
rem The environment comes from scripts\utils\idfenv.py --dump (KEY=VALUE lines), through a file: for /f hides the
rem exit code of a command it runs.
set "_IDFENV_DUMP=%TEMP%\idfenv-%RANDOM%%RANDOM%.txt"
call python "%~dp0utils\idfenv.py" --dump > "%_IDFENV_DUMP%" || (
  echo idfenv: no ESP-IDF install found - run the ESP-IDF export script instead 1>&2
  del "%_IDFENV_DUMP%" 2>nul
  set "_IDFENV_DUMP="
  exit /b 1
)
for /f "usebackq delims=" %%l in ("%_IDFENV_DUMP%") do set "%%l"
del "%_IDFENV_DUMP%" 2>nul
set "_IDFENV_DUMP="
set "PYTHON="
exit /b 0
