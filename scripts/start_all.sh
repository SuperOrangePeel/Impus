#!/usr/bin/env bash
# Impus 一键启动脚本：按依赖顺序启动 logic_server -> comet_server -> job_server [-> web_demo_server]
# 可选环境变量：
#   IMPUS_MYSQL_PASSWORD   MySQL 密码（覆盖 conf/*.conf）
#   IMPUS_ADMIN_PASSWORD   管理后台密码
#   IMPUS_START_WEB=1      同时启动 Web 演示服务（默认端口 9001）
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${PROJECT_ROOT}/build}"
CONF_DIR="${PROJECT_ROOT}/conf"
LOG_DIR="${PROJECT_ROOT}/logs"
mkdir -p "${LOG_DIR}"

check_port() {
  ss -tln 2>/dev/null | grep -q ":$1 "
}

wait_for_port() {
  local port=$1
  local name=$2
  for _ in $(seq 1 20); do
    if check_port "${port}"; then
      echo "[OK] ${name} listening on :${port}"
      return 0
    fi
    sleep 0.5
  done
  echo "[ERROR] ${name} failed to start on :${port}, check ${LOG_DIR}/"
  return 1
}

if ! check_port 6379; then
  echo "[WARN] Redis (:6379) is not listening; please start Redis first."
fi
if ! check_port 9092; then
  echo "[WARN] Kafka (:9092) is not listening; please start Kafka first."
fi
if ! check_port 3306; then
  echo "[WARN] MySQL (:3306) is not listening; please start MySQL first."
fi

cd "${PROJECT_ROOT}"

if ! pgrep -f "${BUILD_DIR}/logic/logic_server" >/dev/null 2>&1; then
  echo "[Impus] Starting logic_server..."
  nohup "${BUILD_DIR}/logic/logic_server" "${CONF_DIR}/logic.conf" >/dev/null 2>&1 &
  wait_for_port 9100 "Logic gRPC"
  wait_for_port 9101 "Logic HTTP"
fi

if ! pgrep -f "${BUILD_DIR}/comet/comet_server" >/dev/null 2>&1; then
  echo "[Impus] Starting comet_server..."
  nohup "${BUILD_DIR}/comet/comet_server" "${CONF_DIR}/comet.conf" >/dev/null 2>&1 &
  wait_for_port 9200 "Comet WebSocket"
  wait_for_port 9205 "Comet gRPC"
fi

if ! pgrep -f "${BUILD_DIR}/job/job_server" >/dev/null 2>&1; then
  echo "[Impus] Starting job_server..."
  nohup "${BUILD_DIR}/job/job_server" "${CONF_DIR}/job.conf" >/dev/null 2>&1 &
  sleep 1
  if pgrep -f "${BUILD_DIR}/job/job_server" >/dev/null 2>&1; then
    echo "[OK] Job Server started"
  else
    echo "[ERROR] Job Server failed to start, check ${LOG_DIR}/job.log"
    exit 1
  fi
fi

if [[ "${IMPUS_START_WEB:-0}" == "1" ]]; then
  if ! pgrep -f "${BUILD_DIR}/web_demo/web_demo_server" >/dev/null 2>&1; then
    echo "[Impus] Starting web_demo_server..."
    nohup "${BUILD_DIR}/web_demo/web_demo_server" --port 9001 --doc-root "${PROJECT_ROOT}/web_demo/static" >/dev/null 2>&1 &
    wait_for_port 9001 "Web Demo"
  fi
fi

echo ""
echo "[Impus] Ready:"
echo "  - Logic HTTP / Metrics : http://127.0.0.1:9101  (/health, /metrics)"
echo "  - Logic gRPC           : 127.0.0.1:9100"
echo "  - Comet WebSocket      : ws://127.0.0.1:9200"
echo "  - Comet gRPC           : 127.0.0.1:9205"
