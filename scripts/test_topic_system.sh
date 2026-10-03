#!/bin/bash

echo "=========================================="
echo "测试主题发布订阅系统"
echo "=========================================="

# 测试主题服务端是否运行
echo ""
echo "1. 检查主题服务端状态..."
if ! pgrep -f "topic_server" > /dev/null; then
    echo "❌ 主题服务端未运行"
    echo "   请先启动: SERVICE_BUS_DB_NAME=service_bus_rpc SERVICE_BUS_DB_USER=service_bus_rpc ./build/topic_server 8086 mysql"
    exit 1
fi
echo "✅ 主题服务端正在运行"

# 测试订阅客户端是否运行
echo ""
echo "2. 检查订阅客户端状态..."
CLIENT_COUNT=$(pgrep -f "topic_subscriber" | wc -l)
if [ $CLIENT_COUNT -eq 0 ]; then
    echo "❌ 订阅客户端未运行"
    echo "   请先启动: ./scripts/start_topic_clients.sh 8086 9001 3"
    exit 1
fi
echo "✅ 发现 $CLIENT_COUNT 个订阅客户端"

# 测试注册中心是否运行
echo ""
echo "3. 检查注册中心状态..."
if ! pgrep -f "registry_example" > /dev/null; then
    echo "❌ 注册中心未运行"
    echo "   请先启动: SERVICE_BUS_DB_NAME=service_bus_rpc SERVICE_BUS_DB_USER=service_bus_rpc ./build/registry_example 8081"
    exit 1
fi
echo "✅ 注册中心正在运行"

# 测试客户端HTTP接口
echo ""
echo "4. 测试订阅客户端HTTP接口..."
for PORT in 9001 9002 9003; do
    RESPONSE=$(curl -s http://127.0.0.1:$PORT/status 2>&1)
    if echo "$RESPONSE" | grep -q "connected"; then
        echo "✅ Client-$((PORT-9000)) (端口$PORT) - 在线"
    else
        echo "⚠️  Client-$((PORT-9000)) (端口$PORT) - 无响应"
    fi
done

# 测试注册中心主题API
echo ""
echo "5. 测试注册中心主题API..."
TOPICS=$(curl -s http://127.0.0.1:8082/api/topics 2>&1)
if echo "$TOPICS" | grep -q "success"; then
    echo "✅ 主题列表API正常"
else
    echo "⚠️  主题列表API异常"
fi

echo ""
echo "=========================================="
echo "✅ 系统测试完成！"
echo "=========================================="
echo ""
echo "现在可以打开浏览器访问："
echo "  http://127.0.0.1:8082"
echo ""
echo "然后点击左侧菜单 '主题发布订阅'"
echo ""
