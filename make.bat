@echo off
setlocal

for %%F in (dsconv2.c common.c options.c processing.c results.c result_filter.c clang_runner.c ast_scan.c source_scan.c) do (
    for /f %%L in ('find /v /c "" ^< "%%F"') do (
        if %%L GTR 1500 (
            echo ERROR: %%F exceeds the 1500-line limit.
            echo Build cancelled.
            pause
            exit /b 1
        )
    )
)

gcc dsconv2.c common.c options.c processing.c results.c result_filter.c clang_runner.c ast_scan.c source_scan.c -o dsconv2.exe
if errorlevel 1 (
    echo ERROR: Build failed.
    pause
    exit /b 1
)

copy /y dsconv2.exe dsconv.exe >nul
if errorlevel 1 (
    echo ERROR: Could not update dsconv.exe.
    pause
    exit /b 1
)

pause
cmd /k