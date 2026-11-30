@echo off
title Tesla Dash HMI Simulator Launcher
color 0B

:: ── Auto-elevate to Administrator ──────────────────────────────────
:: Required because name_overwrite=True needs to rename the Windows BT adapter.
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [!] Requesting Administrator privileges...
    powershell -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

echo ==========================================================
echo        Tesla BLE HMI Simulator  [Administrator Mode]
echo ==========================================================
echo.

:: ── Check Python ──────────────────────────────────────────────────
py --version >nul 2>&1
if %errorlevel% neq 0 (
    color 0C
    echo [-] Error: Python 3 not found. Please install Python 3 and add to PATH.
    pause
    exit /b
)

:: ── Install dependencies ──────────────────────────────────────────
echo [+] Validating dependencies...
py -m pip install -r "%~dp0requirements.txt" -q
echo.

:: ── Launch simulator ──────────────────────────────────────────────
echo [+] Starting BLE Telemetry Simulation Service (Admin)...
cd /d "%~dp0"

:: ── Client pairing whitelist (simulates a paired Tesla vehicle) ────
:: Must match ESP32 key: TESLA-DASHBOARD\include\secrets\tesla_client_key.h
:: NOTE: CLIENT_PUB currently matches the WeChat miniapp key
:: (tesla-miniapp/config/secret.js priv E861...9FA8 -> pub 04a08eb1...ed4e83).
:: Keys not in this whitelist are rejected at handshake; the pairing
:: (add-key-request + NFC tap) flow starts: the GUI pops up the "🔑 BLE 配钥授权"
:: dialog and the "配钥授权" banner row turns red.
:: After changing the ESP32 private key, re-derive the public key with:
::   py -3 -c "from cryptography.hazmat.primitives.asymmetric import ec;from cryptography.hazmat.primitives import serialization as s;k=ec.derive_private_key(int('PRIVHEX',16),ec.SECP256R1());print(k.public_key().public_bytes(s.Encoding.X962,s.PublicFormat.UncompressedPoint).hex())"
:: Remove --client-pub below to disable the whitelist (any valid key accepted).
::
:: Pairing a new key (add-key-request):
::   1) Flash an ESP32 key that is NOT in this whitelist (or change CLIENT_PUB below)
::   2) Start this script, then approve in the popped-up dialog (or the red
::      "🔑 轻点钥匙卡（批准）" button in the "配钥授权" banner row)
::   3) Or start sim_server.py manually with --pair-auto for unattended approval
:: See docs/PAIRING.md for the full protocol walkthrough.
set "CLIENT_PUB=04b2b6bc68c2da0665ce656815594996c62394edd8bea905fe781a754fe6a845a714330902f225e9269d466e05b349981fda9d85cc23c6fb444aa73b629105dc6e"

py sim_server.py --client-pub %CLIENT_PUB%

pause
