@echo off
rem Startet den Sensor-Server. Zusaetzliche Optionen werden durchgereicht, z. B.:
rem   start_server.bat --port COM7
rem   start_server.bat --demo
cd /d "%~dp0"
python server.py %*
pause
