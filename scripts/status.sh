#!/usr/bin/env bash
check_port() {
  if ss -tln 2>/dev/null | grep -q ":$2 "; then
    echo "[OK] $1 (:$2)"
  else
    echo "[--] $1 (:$2)"
  fi
}

echo "=== Impus Service Status ==="
check_port "MySQL" 3306
check_port "Redis" 6379
check_port "Kafka" 9092
check_port "Logic gRPC" 9100
check_port "Logic HTTP" 9101
check_port "Comet WS" 9200
check_port "Comet gRPC" 9205
check_port "Web Demo" 9001
if pgrep -f job_server >/dev/null 2>&1; then
  echo "[OK] Job Server (Kafka Consumer)"
else
  echo "[--] Job Server"
fi
