#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
port="${1:-8081}"
if ! [[ "$port" =~ ^[0-9]+$ ]] || (( port < 1 || port > 65531 )); then
  echo '用法: scripts/demo_nodes.sh [注册中心端口 1..65531]' >&2
  exit 1
fi
for offset in 2 3 4 5; do
  if (echo > "/dev/tcp/127.0.0.1/$((port + offset))") 2>/dev/null; then
    echo "端口 $((port + offset)) 已被占用" >&2; exit 1
  fi
done
mkdir -p build/demo-logs
./build/rpc_example --registry "$((port + 2))" "$port" >build/demo-logs/add.log 2>&1 &
pids=("$!")
./build/demo_services --registry "$((port + 3))" "$port" >build/demo-logs/strings-arrays.log 2>&1 &
pids+=("$!")
./build/rpc_example --registry "$((port + 4))" "$port" >build/demo-logs/add-replica.log 2>&1 &
pids+=("$!")
./build/demo_services --registry "$((port + 5))" "$port" >build/demo-logs/strings-arrays-replica.log 2>&1 &
pids+=("$!")
echo "服务 PID: ${pids[*]}；日志: build/demo-logs/；按 Ctrl+C 停止所有节点"
echo "重复方法: add, multiply, subtract, max_value；共 10 个演示方法"
trap 'kill "${pids[@]}" 2>/dev/null || true; wait || true' EXIT INT TERM
wait
