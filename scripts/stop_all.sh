#!/usr/bin/env bash
set -u
cd "$(dirname "$0")/.."
REPO_ROOT="$(pwd)"

PID_DIR="build/demo-pids"
count=0

if [[ -d "$PID_DIR" ]]; then
  for pidfile in "$PID_DIR"/*.pid; do
    [[ -e "$pidfile" ]] || continue
    pid=$(cat "$pidfile" 2>/dev/null || true)
    if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
      kill "$pid" 2>/dev/null || true
      count=$((count + 1))
    fi
    rm -f "$pidfile"
  done
fi

# 兜底清理：若 PID 文件缺失，按本仓库 build/ 下的明确二进制名精准清理，不误伤其他进程
for bin in registry_example rpc_example demo_services topic_server topic_subscriber; do
  while read -r pid; do
    [[ -n "$pid" ]] || continue
    if kill -0 "$pid" 2>/dev/null; then
      kill "$pid" 2>/dev/null || true
      count=$((count + 1))
    fi
  done < <(pgrep -f "(^|/)${REPO_ROOT}/build/${bin}( |$)|^\./build/${bin}( |$)" 2>/dev/null || true)
done

sleep 0.5
echo "已停止 $count 个 ServiceBus RPC 演示进程。"
