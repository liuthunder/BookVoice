@echo off
rem BookVoice 回归测试入口：构建（RelWithDebInfo）-> 单元测试 -> UI 自动化测试
rem 用法：test_reg.bat [-nobuild] [-quick]
chcp 65001 >nul
setlocal EnableExtensions
cd /d "%~dp0"

set "SKIPBUILD="
set "QUICK="
for %%A in (%*) do (
    if /I "%%~A"=="-nobuild" set "SKIPBUILD=1"
    if /I "%%~A"=="-quick" set "QUICK=1"
)

rem 清掉小写代理变量，避免 MSVC 报 MSB6001（HTTPS_PROXY 关键字重复）
set https_proxy=
set http_proxy=
set all_proxy=
set no_proxy=

set "CONFIG=RelWithDebInfo"
set "CMAKE_EXE="

if defined SKIPBUILD goto :after_build

echo [1/3] 构建（%CONFIG%）...
call :find_cmake
if not defined CMAKE_EXE (
    echo 未找到 cmake：请安装 CMake 或 Visual Studio（含 C++ 桌面开发工作负载）
    exit /b 1
)
if not exist "build\CMakeCache.txt" (
    "%CMAKE_EXE%" -S . -B build -G "Visual Studio 18 2026" -A x64
    if errorlevel 1 exit /b 1
)
"%CMAKE_EXE%" --build build --config %CONFIG%
if errorlevel 1 (
    echo 构建失败
    exit /b 1
)

:after_build
echo [2/3] 单元测试（BookVoiceTests）
if not exist "build\%CONFIG%\BookVoiceTests.exe" (
    echo 找不到 build\%CONFIG%\BookVoiceTests.exe，请先构建
    exit /b 1
)
rem 必须以项目根目录为当前目录运行，单元测试用相对路径 samples\ 定位样本
"build\%CONFIG%\BookVoiceTests.exe" > "build\unit_test.log" 2>&1
set "UNIT_RC=%ERRORLEVEL%"
findstr /R /C:"^FAIL" /C:"^SKIP" /C:"^Passed:" "build\unit_test.log"
if not "%UNIT_RC%"=="0" (
    echo 单元测试失败，详见 build\unit_test.log
    type "build\unit_test.log"
    exit /b 1
)

echo [3/3] 界面自动化测试（test\ui_tests.ps1）
set "UI_ARGS="
if defined QUICK set "UI_ARGS=-Quick"
powershell -NoProfile -ExecutionPolicy Bypass -File "test\ui_tests.ps1" %UI_ARGS%
set "UI_RC=%ERRORLEVEL%"
if not "%UI_RC%"=="0" (
    echo 界面自动化测试失败
    exit /b 1
)

echo.
echo 全部回归测试通过
exit /b 0

:find_cmake
for /f "delims=" %%I in ('where cmake 2^>nul') do if not defined CMAKE_EXE set "CMAKE_EXE=%%I"
if defined CMAKE_EXE goto :eof
for /d %%V in ("C:\Program Files\Microsoft Visual Studio\18\*") do (
    if exist "%%~V\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE_EXE=%%~V\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)
if defined CMAKE_EXE goto :eof
for /d %%V in ("C:\Program Files\Microsoft Visual Studio\2022\*") do (
    if exist "%%~V\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE_EXE=%%~V\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)
goto :eof