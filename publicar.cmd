@echo off
rem Lanca uma versao nova:  publicar.cmd 2.1.1 "O que mudou" "Outra mudanca"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0ferramentas\publicar.ps1" %*
