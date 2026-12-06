@echo off
taskkill /F /IM ide.exe /T >nul 2>&1
taskkill /F /IM blitzcc.exe /T >nul 2>&1
taskkill /F /IM bblaunch.exe /T >nul 2>&1
taskkill /F /IM runtime.exe /T >nul 2>&1
taskkill /F /IM link.exe /T >nul 2>&1
exit
