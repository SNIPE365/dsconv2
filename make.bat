@echo off
setlocal

for %%F in (dsconv2.c common.c options.c processing.c results.c result_filter.c clang_runner.c ast_scan.c source_scan.c backend.c preprocessor.c) do (
    for /f %%L in ('find /v /c "" ^< "%%F"') do (
        if %%L GTR 1500 (
            echo ERROR: %%F exceeds the 1500-line limit.
            echo Build cancelled.
            pause
            exit /b 1
        )
    )
)

call build_backend.bat
if errorlevel 1 (
    pause
    exit /b 1
)

set SOURCES=dsconv2.c common.c options.c processing.c results.c result_filter.c clang_runner.c ast_scan.c source_scan.c
backend.exe -I. %SOURCES%
if errorlevel 1 (
    echo ERROR: Source transformation failed.
    pause
    exit /b 1
)

for %%F in (%SOURCES%) do (
    preprocessor.exe "processed\%%F"
    if errorlevel 1 (
        echo ERROR: Return transformation failed for %%F.
        pause
        exit /b 1
    )
)

gcc processed\dsconv2.c processed\common.c processed\options.c processed\processing.c processed\results.c processed\result_filter.c processed\clang_runner.c processed\ast_scan.c processed\source_scan.c -o dsconv2.exe
if errorlevel 1 (
    echo ERROR: Transformed build failed.
    pause
    exit /b 1
)

pause
cmd /k