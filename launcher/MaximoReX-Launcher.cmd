@echo off
rem Abre o Maximo ReX Launcher com o Python portátil da base Fênix (sem janela de console extra).
setlocal
set "PY=%~dp0..\..\..\toolchain\python\pythonw.exe"
if not exist "%PY%" set "PY=%~dp0..\..\..\toolchain\python\python.exe"
if not exist "%PY%" set "PY=pythonw"
start "" "%PY%" "%~dp0launcher.py" %*
