@echo off
setlocal enableDelayedExpansion

set SOURCE_ROOT=%cd%
set DEPLOY_DIR=%SOURCE_ROOT%\build\deploy-x64-release

echo === Building Moonlight-Qt (Release x64) ===
call scripts\build-arch.bat Release
if !ERRORLEVEL! NEQ 0 exit /b !ERRORLEVEL!

echo === Building Tailscale Go plugin (moonlight_tailscale.dll) ===
pushd "%SOURCE_ROOT%\tailscale-plugin"
set CGO_ENABLED=1
set GOOS=windows
set GOARCH=amd64
go mod tidy
if !ERRORLEVEL! NEQ 0 exit /b !ERRORLEVEL!
go build -buildmode=c-shared -ldflags="-s -w" -o "%DEPLOY_DIR%\moonlight_tailscale.dll" .
if !ERRORLEVEL! NEQ 0 exit /b !ERRORLEVEL!
del /f /q "%DEPLOY_DIR%\moonlight_tailscale.h" 2>nul
popd

echo === Enabling Portable Mode ===
type nul > "%DEPLOY_DIR%\portable.dat"

echo === Packaging Portable Zip ===
if exist "%SOURCE_ROOT%\build\Moonlight-Tailscale-Windows-x64.zip" del /f /q "%SOURCE_ROOT%\build\Moonlight-Tailscale-Windows-x64.zip"
powershell -NoProfile -Command "Compress-Archive -Path '%DEPLOY_DIR%\*' -DestinationPath '%SOURCE_ROOT%\build\Moonlight-Tailscale-Windows-x64.zip' -Force"
if !ERRORLEVEL! NEQ 0 exit /b !ERRORLEVEL!

echo Done: build\Moonlight-Tailscale-Windows-x64.zip
