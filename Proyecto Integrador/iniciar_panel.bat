@echo off
setlocal
cd /d "%~dp0"
set PORT=8000

where python >nul 2>nul
if %errorlevel%==0 (
  set "PY=python"
) else (
  where py >nul 2>nul
  if %errorlevel%==0 (
    set "PY=py -3"
  ) else (
    echo No se encontro Python 3 en este equipo.
    echo Instala Python desde https://www.python.org/downloads/ y vuelve a ejecutar este archivo.
    pause
    exit /b 1
  )
)

for /f "delims=" %%i in ('powershell -NoProfile -Command "(Get-NetIPAddress -AddressFamily IPv4 ^| Where-Object {$_.PrefixOrigin -ne 'WellKnown'} ^| Select-Object -First 1).IPAddress"') do set "LOCALIP=%%i"

echo.
echo SmartClean listo.
echo En esta PC:      http://localhost:%PORT%/SmartClean_Construccion_Realista.html
if defined LOCALIP echo En otras PCs:    http://%LOCALIP%:%PORT%/SmartClean_Construccion_Realista.html
echo.
echo Deja esta ventana abierta mientras uses el panel. Ctrl+C para detener.
echo.

start "" "http://localhost:%PORT%/SmartClean_Construccion_Realista.html"
%PY% -m http.server %PORT%
