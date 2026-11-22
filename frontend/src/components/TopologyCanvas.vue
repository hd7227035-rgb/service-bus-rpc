<script setup>
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { VueFlow, useVueFlow } from '@vue-flow/core'
import { Background } from '@vue-flow/background'
import { Controls } from '@vue-flow/controls'
import TopologyCardNode from './TopologyCardNode.vue'
import Topology3D from './Topology3D.vue'

const props = defineProps({
  nodes: { type: Array, default: () => [] },
  topicServer: { type: Object, default: () => ({ online: false, topic_count: 0 }) },
  topicClients: { type: Array, default: () => [] }
})

const viewMode = ref('2d')
const showStandby = ref(true)
const topo2dRef = ref(null)
const { fitView } = useVueFlow('service-bus-topo')
let topoResizeObserver = null

onMounted(() => {
  if (topo2dRef.value) {
    topoResizeObserver = new ResizeObserver(() => {
      if (viewMode.value === '2d') {
        requestAnimationFrame(() => fitView({ padding: 0.14 }))
      }
    })
    topoResizeObserver.observe(topo2dRef.value)
  }
})

onUnmounted(() => {
  topoResizeObserver?.disconnect()
})

const flowElements = computed(() => {
  const visibleRpc = props.nodes.filter(n => showStandby.value || n.online)
  const rpcCount = visibleRpc.length
  const rpcCols = Math.min(4, Math.max(1, rpcCount))
  const rpcGapX = 225
  const rpcStartX = 20

  const tsOnline = Boolean(props.topicServer?.online)
  const tclients = props.topicClients || []

  const nodeList = [
    {
      id: 'gateway',
      type: 'card',
      position: { x: 350, y: 18 },
      data: {
        role: 'gateway',
        status: 'online',
        title: 'Web 控制台 & 压测引擎',
        subtitle: '127.0.0.1:8082 (HTTP)',
        badge: '运行中',
        meta: 'Boost.Beast · 自适应选路'
      }
    },
    {
      id: 'registry',
      type: 'card',
      position: { x: 165, y: 148 },
      data: {
        role: 'registry',
        status: 'online',
        title: 'RegisterServer 注册中心',
        subtitle: '127.0.0.1:8081 (TCP)',
        badge: '核心',
        meta: '服务发现 · 30s/90s 心跳治理'
      }
    },
    {
      id: 'topic-server',
      type: 'card',
      position: { x: 640, y: 148 },
      data: {
        role: 'topic',
        status: tsOnline ? 'online' : 'offline',
        title: 'TopicServer 主题中心',
        subtitle: '127.0.0.1:18086 (TCP)',
        badge: tsOnline ? '在线' : '离线',
        meta: tsOnline
          ? `${props.topicServer.topic_count || 0} 个活跃主题 · ${tclients.length} 客户端`
          : '请运行启动脚本拉起主题服务'
      }
    }
  ]

  const edgeList = [
    {
      id: 'e-gw-reg',
      source: 'gateway',
      target: 'registry',
      label: '发现 / 压测',
      animated: true,
      style: { stroke: '#6366f1', strokeWidth: 2 },
      labelBgStyle: { fill: '#ffffff', fillOpacity: 0.9 },
      labelStyle: { fill: '#4f46e5', fontSize: 11, fontWeight: 600 }
    },
    {
      id: 'e-gw-topic',
      source: 'gateway',
      target: 'topic-server',
      label: '主题控制',
      animated: tsOnline,
      style: { stroke: tsOnline ? '#0ea5e9' : '#cbd5e1', strokeWidth: 2, strokeDasharray: tsOnline ? '' : '5 5' },
      labelBgStyle: { fill: '#ffffff', fillOpacity: 0.9 },
      labelStyle: { fill: '#0284c7', fontSize: 11, fontWeight: 600 }
    }
  ]

  // RPC 节点整齐排布在左下方（最多 2 行 × 4 列，完全零重叠）
  visibleRpc.forEach((n, idx) => {
    const col = idx % rpcCols
    const row = Math.floor(idx / rpcCols)
    const isOnline = Boolean(n.online)
    const mode = n.fault_mode || 'normal'
    const status = !isOnline ? 'offline' : mode === 'failing' ? 'failing' : mode === 'slow' ? 'slow' : 'online'
    const badge = !isOnline ? '备用' : mode === 'failing' ? `${n.fail_rate}%故障` : mode === 'slow' ? `+${n.delay_ms}ms` : '在线'
    const id = `rpc-${n.port}`
    nodeList.push({
      id,
      type: 'card',
      position: { x: rpcStartX + col * rpcGapX, y: 295 + row * 116 },
      data: {
        role: 'rpc',
        status,
        title: n.label || `RPC 节点 :${n.port}`,
        subtitle: `127.0.0.1:${n.port}`,
        badge,
        meta: isOnline ? `${n.method_count} 个已注册服务方法` : '未启动 · 可一键动态上线'
      }
    })
    edgeList.push({
      id: `e-reg-${id}`,
      source: 'registry',
      target: id,
      animated: isOnline,
      style: {
        stroke: !isOnline ? '#cbd5e1' : mode === 'failing' ? '#ef4444' : mode === 'slow' ? '#f59e0b' : '#10b981',
        strokeWidth: isOnline ? 1.8 : 1.2,
        strokeDasharray: isOnline ? '' : '5 5'
      }
    })
  })

  // 主题订阅客户端排布在右下方
  tclients.forEach((c, idx) => {
    const id = `sub-${c.port}`
    const cOnline = Boolean(c.online)
    nodeList.push({
      id,
      type: 'card',
      position: { x: 960, y: 270 + idx * 102 },
      data: {
        role: 'client',
        status: cOnline ? 'online' : 'offline',
        title: c.name,
        subtitle: `127.0.0.1:${c.port}`,
        badge: cOnline ? '已订阅' : '离线',
        meta: `累计接收广播 ${c.messages} 条`
      }
    })
    edgeList.push({
      id: `e-ts-${id}`,
      source: 'topic-server',
      target: id,
      label: idx === 0 ? 'Pub/Sub 推送' : '',
      animated: cOnline && tsOnline,
      style: { stroke: cOnline ? '#f59e0b' : '#cbd5e1', strokeWidth: 1.8 },
      labelBgStyle: { fill: '#ffffff', fillOpacity: 0.9 },
      labelStyle: { fill: '#d97706', fontSize: 11 }
    })
  })

  return { nodes: nodeList, edges: edgeList }
})

watch([() => props.nodes.length, showStandby, viewMode], () => {
  if (viewMode.value === '2d') {
    setTimeout(() => fitView({ padding: 0.14, duration: 250 }), 60)
  }
})
</script>

<template>
  <div>
    <div class="topo-switch-bar">
      <div class="topo-legend">
        <span class="leg-item"><i class="leg-dot" style="background:#10b981"></i>正常在线</span>
        <span class="leg-item"><i class="leg-dot" style="background:#f59e0b"></i>慢节点 / 订阅端</span>
        <span class="leg-item"><i class="leg-dot" style="background:#ef4444"></i>故障节点</span>
        <span class="leg-item"><i class="leg-dot" style="background:#94a3b8"></i>备用 / 离线</span>
      </div>
      <div class="topo-actions">
        <el-checkbox v-model="showStandby" size="small">显示备用节点槽位 (8087~8090)</el-checkbox>
        <el-radio-group v-model="viewMode" size="small">
          <el-radio-button value="2d">2D 专业架构图</el-radio-button>
          <el-radio-button value="3d">3D 立体旋转拓扑</el-radio-button>
        </el-radio-group>
      </div>
    </div>

    <div v-if="viewMode === '2d'" ref="topo2dRef" class="topo2d-wrap">
      <VueFlow
        id="service-bus-topo"
        :nodes="flowElements.nodes"
        :edges="flowElements.edges"
        :fit-view-on-init="true"
        :min-zoom="0.35"
        :max-zoom="1.8"
      >
        <template #node-card="nodeProps">
          <TopologyCardNode :data="nodeProps.data" />
        </template>
        <Background pattern-color="#e2e8f0" :gap="20" />
        <Controls position="bottom-left" />
      </VueFlow>
    </div>

    <Topology3D
      v-else
      :nodes="nodes"
      :topic-server="topicServer"
      :topic-clients="topicClients"
      :show-standby="showStandby"
    />
  </div>
</template>

<style scoped>
.topo-switch-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 12px;
  margin-bottom: 12px;
}
.topo-legend {
  display: flex;
  align-items: center;
  gap: 14px;
  flex-wrap: wrap;
  font-size: 12px;
  color: #475569;
}
.leg-item {
  display: inline-flex;
  align-items: center;
  gap: 5px;
}
.leg-dot {
  width: 9px;
  height: 9px;
  border-radius: 50%;
  display: inline-block;
}
.topo-actions {
  display: flex;
  align-items: center;
  gap: 14px;
  flex-wrap: wrap;
}
.topo2d-wrap {
  width: 100%;
  height: 460px;
  border: 1px solid #e2e8f0;
  border-radius: 8px;
  background: #ffffff;
  overflow: hidden;
}
</style>
