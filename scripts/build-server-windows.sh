#!/usr/bin/env bash
# Builds the built-in host server for Windows (pure Go, no cgo): build/gamelink-server.exe
#   scripts/build-server-windows.sh [build-dir]        needs: go
# The service starts this exe when a player hosts without a server of their own (docs/SERVICE.md). Ports: TCP 47620, UDP 47621-47623, TCP 47623.
set -euo pipefail
cd "$(dirname "$0")/.."
b="${1:-build}"; mkdir -p "$b"
( cd services/server && GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" -o "../../$b/gamelink-server.exe" ./cmd/gamelink-server )
echo "built $b/gamelink-server.exe"
