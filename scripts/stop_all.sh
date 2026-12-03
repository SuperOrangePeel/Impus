#!/usr/bin/env bash
# Impus 优雅停机脚本：先停接入层 Comet，再停 Job 与 Logic，确保在途消息有序排空
set -euo pipefail

for proc in web_demo_server comet_server job_server logic_server; do
  if pgrep -f "${proc}" >/dev/null 2>&1; then
    echo "[Impus] Stopping ${proc}..."
    pkill -TERM -f "${proc}" 2>/dev/null || true
  fi
done

sleep 1
echo "[Impus] All Impus services stopped."
