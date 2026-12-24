#!/bin/bash
# Verification script for GCE deployment
set -euo pipefail

SERVER_IP="${1:-}"
SERVER_PORT="${2:-7001}"

if [ -z "${SERVER_IP}" ]; then
    echo "Usage: $0 <SERVER_IP> [SERVER_PORT]"
    exit 1
fi

echo "🔍 Verifying GCE Internal Deployment at ${SERVER_IP}:${SERVER_PORT}..."
echo "Note: Ensure you are connected via VPN or using IAP Tunnel to reach this internal IP."

# 1. Check if the game server TCP port is open
echo "Step 1: Checking connectivity to internal port ${SERVER_PORT}..."
if nc -zv -w5 "${SERVER_IP}" "${SERVER_PORT}" >/dev/null 2>&1; then
    echo "✅ Port ${SERVER_PORT} is open and reachable."
else
    echo "❌ Port ${SERVER_PORT} is closed or unreachable. Check firewall rules."
    exit 1
fi

# 2. Verify JSON protocol responsiveness with a valid NUL-terminated MSG_LEAVE (200) packet
echo "Step 2: Testing server responsiveness (NUL-terminated JSON MSG_LEAVE probe)..."
if printf '{"id":200}\0' | nc -w2 "${SERVER_IP}" "${SERVER_PORT}" > /dev/null; then
    echo "✅ Server accepted valid NUL-terminated JSON leave packet."
else
    echo "❌ Server refused connection or protocol probe failed."
    exit 1
fi

echo "🎉 GCE Verification Complete!"
