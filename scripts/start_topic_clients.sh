#!/bin/bash
# 在仓库根目录运行；主题默认 18086（RPC 示例占 8083–8086），控制端口默认 19001–19003。
# 注册中心默认探测这三个端口；更改时同步设置 SERVICE_BUS_TOPIC_CLIENT_PORTS，详见 CONSOLE_HANDOFF.md。
set -u
TOPIC_SERVER_PORT=${1:-18086}
BASE_CONTROL_PORT=${2:-19001}
CLIENT_COUNT=${3:-3}
if [[ ! $TOPIC_SERVER_PORT =~ ^[0-9]+$ || ! $BASE_CONTROL_PORT =~ ^[0-9]+$ || ! $CLIENT_COUNT =~ ^[0-9]+$ ]] ||
   (( TOPIC_SERVER_PORT < 1 || TOPIC_SERVER_PORT > 65535 || BASE_CONTROL_PORT < 1 || CLIENT_COUNT < 1 || CLIENT_COUNT > 64 || BASE_CONTROL_PORT + CLIENT_COUNT - 1 > 65535 )); then
    echo '用法: scripts/start_topic_clients.sh [主题端口] [控制起始端口] [数量1..64]' >&2
    exit 1
fi
if [[ ! -x ./build/topic_subscriber ]]; then
    echo '请先构建 build/topic_subscriber' >&2
    exit 1
fi
PIDS=()
cleanup() {
    trap - INT TERM EXIT
    if ((${#PIDS[@]})); then
        kill "${PIDS[@]}" 2>/dev/null || true
        wait "${PIDS[@]}" 2>/dev/null || true
    fi
}
trap cleanup EXIT INT TERM
for ((i=0; i<CLIENT_COUNT; ++i)); do
    port=$((BASE_CONTROL_PORT + i))
    if ss -ltn "( sport = :$port )" | grep -q LISTEN; then
        echo "控制端口 $port 已被占用，请先检查 ss -ltnp 或换起始端口" >&2
        exit 1
    fi
    ./build/topic_subscriber "$TOPIC_SERVER_PORT" --control-port "$port" --name "Client-$((i+1))" &
    pid=$!
    PIDS+=("$pid")
    ready=0
    for ((attempt=0; attempt<30; ++attempt)); do
        if ! kill -0 "$pid" 2>/dev/null; then
            echo "客户端 $port 启动失败，请查看上面的错误；请确认主题服务已启动" >&2
            exit 1
        fi
        status=$(curl -fsS --max-time 1 "http://127.0.0.1:$port/status" 2>/dev/null) || status=
        if [[ $status == *'"name":"Client-'"$((i+1))"'"'* ]]; then
            if kill -0 "$pid" 2>/dev/null; then ready=1; break; fi
        fi
        sleep 0.2
    done
    if (( ! ready )); then
        echo "客户端 $port 未就绪，主题服务可能不可连接" >&2
        exit 1
    fi
    echo "Client-$((i+1)) 已就绪：127.0.0.1:$port (PID $pid)"
done
echo "供注册中心发现：SERVICE_BUS_TOPIC_CLIENT_PORTS=$(seq -s, "$BASE_CONTROL_PORT" $((BASE_CONTROL_PORT + CLIENT_COUNT - 1)))"
echo '按 Ctrl+C 停止本脚本启动的客户端'
wait