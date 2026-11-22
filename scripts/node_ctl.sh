#!/usr/bin/env bash
# 终端动态管理演示节点池 (8083..8090)，与 Web 控制台的“上线/下线”按钮完全共享 PID 状态
set -euo pipefail
cd "$(dirname "$0")/.."

PID_DIR="build/demo-pids"
LOG_DIR="build/demo-logs"
mkdir -p "$PID_DIR" "$LOG_DIR"

usage() {
  echo "用法:"
  echo "  bash scripts/node_ctl.sh list               # 查看 8083..8090 节点在线/备用状态"
  echo "  bash scripts/node_ctl.sh start <端口>       # 上线指定节点 (如 8087 / 8088)"
  echo "  bash scripts/node_ctl.sh stop <端口>        # 下线指定节点 (如 8085 / 8087)"
  exit 1
}

binary_for_port() {
  case "$1" in
    8083|8085|8087|8089) echo "rpc_example" ;;
    8084|8086|8088|8090) echo "demo_services" ;;
    *) echo "" ;;
  esac
}

cmd="${1:-}"
case "$cmd" in
  list)
    printf "%-8s %-15s %-10s %-8s\n" "端口" "节点类型" "状态" "PID"
    for p in 8083 8084 8085 8086 8087 8088 8089 8090; do
      bin=$(binary_for_port "$p")
      pidfile="$PID_DIR/node-$p.pid"
      pid="-"
      state="备用/离线"
      if [[ -f "$pidfile" ]]; then
        cand=$(cat "$pidfile" 2>/dev/null || true)
        if [[ -n "$cand" ]] && kill -0 "$cand" 2>/dev/null; then
          pid="$cand"
          state="在线运行"
        fi
      fi
      printf "%-8s %-15s %-10s %-8s\n" "$p" "$bin" "$state" "$pid"
    done
    ;;
  start)
    port="${2:-}"
    bin=$(binary_for_port "$port")
    [[ -n "$bin" ]] || { echo "错误: 端口须在 8083..8090 之间" >&2; exit 1; }
    pidfile="$PID_DIR/node-$port.pid"
    if [[ -f "$pidfile" ]]; then
      cand=$(cat "$pidfile" 2>/dev/null || true)
      if [[ -n "$cand" ]] && kill -0 "$cand" 2>/dev/null; then
        echo "节点 :$port 已在运行 (PID $cand)"
        exit 0
      fi
    fi
    "./build/$bin" --registry "$port" 8081 >"$LOG_DIR/node-$port.log" 2>&1 &
    pid=$!
    echo "$pid" >"$pidfile"
    sleep 0.4
    if kill -0 "$pid" 2>/dev/null; then
      echo "已上线节点 127.0.0.1:$port ($bin, PID $pid)"
    else
      rm -f "$pidfile"
      echo "启动失败，请查看 $LOG_DIR/node-$port.log" >&2
      exit 1
    fi
    ;;
  stop)
    port="${2:-}"
    bin=$(binary_for_port "$port")
    [[ -n "$bin" ]] || { echo "错误: 端口须在 8083..8090 之间" >&2; exit 1; }
    pidfile="$PID_DIR/node-$port.pid"
    if [[ ! -f "$pidfile" ]]; then
      echo "节点 :$port 未在运行"
      exit 0
    fi
    pid=$(cat "$pidfile" 2>/dev/null || true)
    if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
      kill "$pid" 2>/dev/null || true
      sleep 0.3
      kill -0 "$pid" 2>/dev/null && kill -9 "$pid" 2>/dev/null || true
      echo "已优雅下线节点 127.0.0.1:$port (PID $pid)"
    else
      echo "节点 :$port 已停止"
    fi
    rm -f "$pidfile"
    ;;
  *)
    usage
    ;;
esac
