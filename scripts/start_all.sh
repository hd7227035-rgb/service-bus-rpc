#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

PID_DIR="build/demo-pids"
LOG_DIR="build/demo-logs"
mkdir -p "$PID_DIR" "$LOG_DIR"

if [[ -n "$(ls -A "$PID_DIR" 2>/dev/null || true)" ]]; then
  echo "检测到已有演示进程 PID 记录，先执行清理..."
  bash scripts/stop_all.sh
fi

for bin in registry_example rpc_example demo_services topic_server topic_subscriber; do
  if [[ ! -x "./build/$bin" ]]; then
    echo "缺少可执行文件 build/$bin，正在自动编译..."
    cmake --build build -j2
    break
  fi
done

if [[ ! -f "frontend/dist/index.html" ]]; then
  echo "缺少 frontend/dist/index.html，正在构建前端..."
  (cd frontend && npm run build)
fi

check_port_free() {
  local p="$1"
  if ss -ltn "( sport = :$p )" 2>/dev/null | grep -q LISTEN; then
    echo "错误: 端口 $p 已被占用，请先停止占用进程 (可用 ss -ltnp | grep :$p 查看)" >&2
    exit 1
  fi
}

for p in 8081 8082 8083 8084 8085 8086 18086 18087 19001 19002 19003 19083 19084 19085 19086; do
  check_port_free "$p"
done

USE_MYSQL=0
if mysql -u service_bus_rpc service_bus_rpc -e "SELECT 1;" >/dev/null 2>&1; then
  USE_MYSQL=1
elif sudo -n service mysql start >/dev/null 2>&1 && mysql -u service_bus_rpc service_bus_rpc -e "SELECT 1;" >/dev/null 2>&1; then
  USE_MYSQL=1
fi

if [[ "$USE_MYSQL" -eq 1 ]]; then
  echo "MySQL (service_bus_rpc) 已就绪，正在检查扩展表 (11张核心表)..."
  mysql -u service_bus_rpc service_bus_rpc < source/database/extra_tables.sql || true
  export SERVICE_BUS_DB_NAME=service_bus_rpc
  export SERVICE_BUS_DB_USER=service_bus_rpc
else
  echo "提示: 本机 MySQL 未启动或不可达，本次自动切换为「内存降级模式」启动（如需持久化请先执行 sudo service mysql start）"
  unset SERVICE_BUS_DB_NAME || true
fi

export SERVICE_BUS_TOPIC_CLIENT_PORTS="19001,19002,19003,19004,19005"
export SERVICE_BUS_TOPIC_SERVER_HTTP_PORT="18087"

echo "[1/4] 启动服务注册中心 (:8081) 与 Web 控制台 (:8082)..."
./build/registry_example 8081 >"$LOG_DIR/registry.log" 2>&1 &
echo "$!" >"$PID_DIR/registry.pid"

for ((i=0; i<30; ++i)); do
  if curl -fsS --max-time 1 "http://127.0.0.1:8082/api/overview" >/dev/null 2>&1; then
    break
  fi
  sleep 0.2
done

echo "[2/4] 启动 4 个默认 RPC 节点 (:8083 ~ :8086)，另预留 4 个备用节点 (:8087 ~ :8090)..."
./build/rpc_example --registry 8083 8081 >"$LOG_DIR/node-8083.log" 2>&1 &
echo "$!" >"$PID_DIR/node-8083.pid"
./build/demo_services --registry 8084 8081 >"$LOG_DIR/node-8084.log" 2>&1 &
echo "$!" >"$PID_DIR/node-8084.pid"
./build/rpc_example --registry 8085 8081 >"$LOG_DIR/node-8085.log" 2>&1 &
echo "$!" >"$PID_DIR/node-8085.pid"
./build/demo_services --registry 8086 8081 >"$LOG_DIR/node-8086.log" 2>&1 &
echo "$!" >"$PID_DIR/node-8086.pid"
sleep 0.6

echo "[3/4] 启动 TopicServer 主题中心 (:18086)..."
if [[ "$USE_MYSQL" -eq 1 ]]; then
  ./build/topic_server 18086 mysql >"$LOG_DIR/topic-server.log" 2>&1 &
else
  ./build/topic_server 18086 >"$LOG_DIR/topic-server.log" 2>&1 &
fi
echo "$!" >"$PID_DIR/topic-server.pid"

for ((i=0; i<30; ++i)); do
  if curl -fsS --max-time 1 "http://127.0.0.1:18087/status" >/dev/null 2>&1; then
    break
  fi
  sleep 0.2
done

echo "[4/4] 启动 3 个 Topic 订阅客户端 (:19001 ~ :19003)..."
for idx in 1 2 3; do
  cport=$((19000 + idx))
  ./build/topic_subscriber 18086 --control-port "$cport" --name "Client-$idx" >"$LOG_DIR/topic-client-$idx.log" 2>&1 &
  echo "$!" >"$PID_DIR/topic-client-$idx.pid"
  for ((j=0; j<25; ++j)); do
    if curl -fsS --max-time 1 "http://127.0.0.1:$cport/status" >/dev/null 2>&1; then
      break
    fi
    sleep 0.15
  done
done

echo ""
echo "=========================================================="
echo "  ServiceBus RPC 全套系统启动完成!"
echo "  控制台访问地址: http://127.0.0.1:8082/"
echo "  运行模式: $( [[ "$USE_MYSQL" -eq 1 ]] && echo 'MySQL 持久化 (11张核心表)' || echo '内存模式' )"
echo "  日志目录: $LOG_DIR"
echo "  一键停止命令: bash scripts/stop_all.sh"
echo "=========================================================="
