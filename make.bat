@echo off
gcc dsconv2.c clang_runner.c ast_scan.c source_scan.c -o dsconv2.exe
pause && cmd /k