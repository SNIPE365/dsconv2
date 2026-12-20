@echo off
setlocal

gcc backend.c -o backend.exe
if errorlevel 1 (
    echo ERROR: backend.exe build failed.
    exit /b 1
)

gcc preprocessor.c -o preprocessor.exe
if errorlevel 1 (
    echo ERROR: preprocessor.exe build failed.
    exit /b 1
)

echo Built backend.exe and preprocessor.exe.
