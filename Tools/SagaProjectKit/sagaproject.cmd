@echo off
setlocal
set SCRIPT_DIR=%~dp0
for %%I in ("%SCRIPT_DIR%..\..") do set REPOSITORY_ROOT=%%~fI
rem The Windows build lives in Build\windows-msvc-14.38 (scripts\build.ps1).
if defined SAGA_MANAGED_TOOL_STAGE (
    set "STAGE_ROOT=%SAGA_MANAGED_TOOL_STAGE%"
) else if defined SAGA_BUILD_DIR (
    set "STAGE_ROOT=%SAGA_BUILD_DIR%\ManagedToolRuntime"
) else (
    set "STAGE_ROOT=%REPOSITORY_ROOT%\Build\windows-msvc-14.38\ManagedToolRuntime"
)
set PRIVATE_HOST=%STAGE_ROOT%\runtime\dotnet\dotnet.exe
set TOOL_DLL=%STAGE_ROOT%\tools\SagaProjectKit\sagaproject.dll
if not exist "%PRIVATE_HOST%" goto MissingStage
if not exist "%TOOL_DLL%" goto MissingStage
set DOTNET_ROOT=%STAGE_ROOT%\runtime\dotnet
set DOTNET_ROOT_X64=%DOTNET_ROOT%
set DOTNET_HOST_PATH=%PRIVATE_HOST%
set DOTNET_MULTILEVEL_LOOKUP=0
set DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
"%PRIVATE_HOST%" "%TOOL_DLL%" %*
exit /b %ERRORLEVEL%

:MissingStage
echo sagaproject: private managed tool stage is missing; build SagaManagedToolRuntimeStage 1>&2
exit /b 127
