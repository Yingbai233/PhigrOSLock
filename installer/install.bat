@echo off
setlocal EnableExtensions EnableDelayedExpansion
title PhigrOSLock 安装程序
cd /d "%~dp0"
set "BASE=%ProgramFiles%\PhigrOSLock"

fltmc >nul 2>&1
if errorlevel 1 (
  echo 需要管理员权限，正在请求提升...
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set "SRC=%~dp0"
if "%SRC:~-1%"=="\" set "SRC=%SRC:~0,-1%"
set "PAYLOAD=%SRC%\payload"
if not exist "%PAYLOAD%\cp_probe\PhigrOSCredentialProvider.dll" (
  echo [错误] 找不到安装文件，请先把压缩包完整解压，再双击 install.bat。
  pause
  exit /b 1
)

echo ==========================================
echo   PhigrOSLock 自定义登录界面 - 安装
echo   原作者: SeaSinvo (https://github.com/SeaSinvo/PhigrOSLock)
echo   本包为 Yingbai233 维护的 v37b R2 优化版，非上游官方发布。
echo   安装位置: %BASE%
echo ==========================================
echo [1/7] 正在关闭旧版本程序...
sc stop PhigrOSGuard >nul 2>&1
ping -n 2 127.0.0.1 >nul
taskkill /IM phigr_ui.exe /F >nul 2>&1
taskkill /IM phigr_cover.exe /F >nul 2>&1
taskkill /IM phigr_guard.exe /F >nul 2>&1
ping -n 2 127.0.0.1 >nul

echo [2/7] 正在复制程序文件...
if exist "%BASE%\cef" rmdir /s /q "%BASE%\cef"
if exist "%BASE%\merged_ui" rmdir /s /q "%BASE%\merged_ui"
if exist "%BASE%\cp_probe" rmdir /s /q "%BASE%\cp_probe"
mkdir "%BASE%\cef" 2>nul
mkdir "%BASE%\merged_ui" 2>nul
mkdir "%BASE%\cp_probe" 2>nul
xcopy "%PAYLOAD%\cef\*" "%BASE%\cef\" /E /I /Y /Q >nul
if errorlevel 1 ( echo [错误] 程序文件复制失败，请检查磁盘空间或关闭安全软件后重试。 & pause & exit /b 1 )
xcopy "%PAYLOAD%\merged_ui\*" "%BASE%\merged_ui\" /E /I /Y /Q >nul
if errorlevel 1 ( echo [错误] 界面文件复制失败，请检查磁盘空间或关闭安全软件后重试。 & pause & exit /b 1 )
copy /Y "%PAYLOAD%\cp_probe\PhigrOSCredentialProvider.dll" "%BASE%\cp_probe\" >nul
copy /Y "%PAYLOAD%\cp_probe\probe.on" "%BASE%\cp_probe\" >nul
copy /Y "%SRC%\README.md" "%BASE%\README.md" >nul 2>&1
copy /Y "%SRC%\install.bat" "%BASE%\install.bat" >nul
copy /Y "%SRC%\uninstall.bat" "%BASE%\uninstall.bat" >nul
copy /Y "%SRC%\*.txt" "%BASE%\" >nul 2>&1
if not exist "%BASE%\config.ini" copy /Y "%SRC%\config.ini" "%BASE%\config.ini" >nul
if not exist "C:\ProgramData\PhigrOSCP" mkdir "C:\ProgramData\PhigrOSCP"
set "FAST=C:\ProgramData\PhigrOSCP\runtime_fast"
if /I "%BASE:~0,2%"=="%SystemDrive%" goto :skip_runtime_mirror
rem Non-system install: mirror the hot runtime to the system SSD; Guard validates it before use.
if exist "%FAST%" rmdir /s /q "%FAST%"
mkdir "%FAST%\cef" 2>nul
mkdir "%FAST%\merged_ui" 2>nul
xcopy "%BASE%\cef\*" "%FAST%\cef\" /E /I /Y /Q >nul
xcopy "%BASE%\merged_ui\*" "%FAST%\merged_ui\" /E /I /Y /Q >nul
goto :mirror_done
:skip_runtime_mirror
rem Already on the system SSD: keep one runtime copy and remove any old mirror.
if exist "%FAST%" rmdir /s /q "%FAST%"
:mirror_done

echo [3/7] 正在启用自定义登录界面...
set "CLSID={B7A3E1C2-9D4F-4E6A-A1B2-3C4D5E6F7081}"
set "CPDLL=%BASE%\cp_probe\PhigrOSCredentialProvider.dll"
reg add "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" /ve /t REG_SZ /d "PhigrOS Credential Provider" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" /ve /t REG_SZ /d "PhigrOSCredentialProvider" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /ve /t REG_SZ /d "%CPDLL%" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /v ThreadingModel /t REG_SZ /d "Apartment" /f >nul
reg add "HKLM\SOFTWARE\PhigrOSLock" /v InstallDir /t REG_SZ /d "%BASE%" /f >nul

echo [4/7] 正在关闭 Windows 自带的锁屏画面...
reg add "HKLM\SOFTWARE\Policies\Microsoft\Windows\Personalization" /v NoLockScreen /t REG_DWORD /d 1 /f >nul

echo [5/7] 正在确认系统桌面能正常启动...
reg add "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon" /v Shell /t REG_SZ /d "explorer.exe" /f >nul
reg delete "HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" /v Shell /f >nul 2>&1

echo [6/7] 正在配置开机启动保护...
set "GUARD=%BASE%\cef\phigr_guard.exe"
schtasks /Delete /TN "PhigrOSGuard" /F >nul 2>&1
sc stop PhigrOSGuard >nul 2>&1
sc delete PhigrOSGuard >nul 2>&1
ping -n 2 127.0.0.1 >nul
sc create PhigrOSGuard binPath= "\"%GUARD%\" --service" start= auto DisplayName= "PhigrOSLock 登录保护" group= "Event Log" >nul
if errorlevel 1 (
  echo [警告] 标准方式配置失败，正在尝试备用方式...
  schtasks /Create /TN "PhigrOSGuard" /TR "\"%GUARD%\"" /SC ONSTART /RU SYSTEM /RL HIGHEST /F >nul
  schtasks /Run /TN "PhigrOSGuard" >nul 2>&1
) else (
  sc description PhigrOSGuard "PhigrOSLock 开机登录保护" >nul 2>&1
  sc start PhigrOSGuard >nul 2>&1
)

echo [7/7] 正在检查安装结果...
set "OK=1"
if not exist "%BASE%\cp_probe\PhigrOSCredentialProvider.dll" set OK=0
if not exist "%BASE%\cp_probe\probe.on" set OK=0
if not exist "%BASE%\cef\phigr_ui.exe" set OK=0
if not exist "%BASE%\cef\phigr_guard.exe" set OK=0
if not exist "%BASE%\cef\libcef.dll" set OK=0
if not exist "%BASE%\merged_ui\index.html" set OK=0
if not exist "%BASE%\merged_ui\config.json" set OK=0
if not exist "%BASE%\config.ini" set OK=0
if "%OK%"=="0" (
  echo [错误] 安装检查未通过，请检查磁盘空间，或确认安全软件没有拦截。
  pause
  exit /b 1
)

echo.
echo ==========================================
echo   安装完成！安装位置：%BASE%
echo   - 现在按 Win+L 即可看到新的登录界面，密码仍是原 Windows 密码
echo   - 重启电脑后也会自动生效
echo   - 请不要移动或删除本文件夹；需要恢复原生界面时，双击同目录的 uninstall.bat
echo ==========================================
pause
exit /b 0
