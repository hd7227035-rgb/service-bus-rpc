<script setup>
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { VueFlow, MarkerType, useVueFlow } from '@vue-flow/core'
import { Background } from '@vue-flow/background'
import { Controls } from '@vue-flow/controls'
import TopologyCardNode from './TopologyCardNode.vue'
import Topology3D from './Topology3D.vue'

const props = defineProps({
  nodes: { type: Array, default: () => [] },
  consumers: { type: Array, default: () => [] },
  topicServer: { type: Object, default: () => ({ online: false, topic_count: 0 }) },
  topicClients: { type: Array, default: () => [] },
  busyPort: { type: Number, default: null }
})

const emit = defineEmits(['toggle-node', 'navigate', 'reset-consumer'])

const viewMode = ref('2d') // '2d' | '3d' | 'principle'
const layerFilter = ref('all') // 'all' | 'data' | 'control'
const showStandby = ref(true)
const selectedId = ref(null)
const hoveredId = ref(null)
const principleStep = ref('all') // 'all' | 'register' | 'discover' | 'rpc' | 'pubsub'

const topo2dRef = ref(null)
const { fitView } = useVueFlow('service-bus-topo')
let topoResizeObserver = null

onMounted(() => {
  if (topo2dRef.value) {
    topoResizeObserver = new ResizeObserver(() => {
      if (viewMode.value === '2d') {
        requestAnimationFrame(() => fitView({ padding: 0.08 }))
      }
    })
    topoResizeObserver.observe(topo2dRef.value)
  }
})

onUnmounted(() => {
  topoResizeObserver?.disconnect()
})

const effectiveConsumers = computed(() => {
  if (props.consumers?.length) return props.consumers
  return [
    { id: 'gateway-console', label: '控制台调用端', role: 'debug', total_calls: 0, method_count: 0, host_count: 0, cooling_count: 0, targets: [] },
    { id: 'order-consumer', label: '订单业务调用端', role: 'service', total_calls: 0, method_count: 0, host_count: 0, cooling_count: 0, targets: [] },
    { id: 'bench-runner', label: '压测引擎调用端', role: 'benchmark', total_calls: 0, method_count: 0, host_count: 0, cooling_count: 0, targets: [] }
  ]
})

const flowElements = computed(() => {
  const visibleRpc = props.nodes.filter(n => showStandby.value || n.online)
  const tsOnline = Boolean(props.topicServer?.online)
  const tclients = props.topicClients || []
  const consumers = effectiveConsumers.value

  const showControl = layerFilter.value !== 'data'
  const showData = layerFilter.value !== 'control'
  const sel = selectedId.value
  const focusId = selectedId.value || hoveredId.value

  // 1. 双枢纽向外发散排布（RPC 域居左中、Pub/Sub 域居右，保留宽通道）
  const rawNodes = []

  rawNodes.push({
    id: 'registry',
    type: 'card',
    position: { x: 586, y: 12 },
    data: {
      role: 'registry',
      status: 'online',
      title: 'RegisterServer',
      subtitle: '127.0.0.1:8081 (TCP)',
      badge: '注册中心',
      meta: `控制面核心 · ${props.nodes.filter(n => n.online).length} 活跃提供端`
    }
  })

  rawNodes.push({
    id: 'topic-server',
    type: 'card',
    position: { x: 1185, y: 318 },
    data: {
      role: 'topic',
      status: tsOnline ? 'online' : 'offline',
      title: 'TopicServer',
      subtitle: '127.0.0.1:18086 (TCP)',
      badge: tsOnline ? '主题中心' : '离线',
      meta: tsOnline
        ? `${props.topicServer.topic_count || 0} 主题 · ${tclients.length} 客户端`
        : '请启动 topic_server (:18086)'
    }
  })

  // 左翼：服务调用端（大行距外扩，与 RPC 节点保持 160px+ 数据走廊）
  consumers.forEach((c, idx) => {
    const hasCooling = (c.cooling_count || 0) > 0
    rawNodes.push({
      id: `consumer-${c.id}`,
      type: 'card',
      position: { x: 16, y: 168 + idx * 172 },
      data: {
        role: 'consumer',
        status: hasCooling ? 'slow' : 'online',
        title: c.label,
        subtitle: c.id,
        badge: hasCooling ? `${c.cooling_count} 隔离` : (c.total_calls > 0 ? '调用中' : '就绪'),
        meta: c.total_calls > 0
          ? `已调用 ${c.total_calls} 次 · ${c.host_count} 提供端`
          : '连接 :8081 待发现路由'
      }
    })
  })

  // 中域：RPC 服务提供端（错位宽双列，留出 146px+ 控制通道；拆分长括号副标题防截断）
  visibleRpc.forEach((n, idx) => {
    const col = idx % 2
    const row = Math.floor(idx / 2)
    const isOnline = Boolean(n.online)
    const mode = n.fault_mode || 'normal'
    const status = !isOnline ? 'offline' : mode === 'failing' ? 'failing' : mode === 'slow' ? 'slow' : 'online'
    const badge = !isOnline ? '备用' : mode === 'failing' ? `${n.fail_rate}%故障` : mode === 'slow' ? `+${n.delay_ms}ms` : '在线'
    const qpsInfo = isOnline && n.qps_60s > 0 ? ` · ${n.qps_60s.toFixed(0)} QPS` : ''
    const rawLabel = n.label || `RPC 提供端 :${n.port}`
    const matchRole = rawLabel.match(/^(.*?)\s*\((.*?)\)\s*$/)
    const cleanTitle = (matchRole ? matchRole[1] : rawLabel).replace('备用扩容节点', '备用节点')
    const roleTag = matchRole ? `${matchRole[2]} · ` : ''
    rawNodes.push({
      id: `rpc-${n.port}`,
      type: 'card',
      position: { x: col === 0 ? 390 : 785, y: (col === 0 ? 166 : 208) + row * 144 },
      data: {
        role: 'rpc',
        status,
        title: cleanTitle,
        subtitle: `127.0.0.1:${n.port}`,
        badge,
        meta: isOnline ? `${roleTag}${n.method_count} 方法${qpsInfo}` : `${roleTag}备用槽位 · 可点击上线`
      }
    })
  })

  // 右翼：Pub/Sub 客户端沿 TopicServer 向右呈大扇区发散
  const fanPos = [
    { x: 1520, y: 120 },
    { x: 1555, y: 318 },
    { x: 1520, y: 516 }
  ]
  tclients.forEach((c, idx) => {
    const cOnline = Boolean(c.online)
    const pt = fanPos[idx] || { x: 1520, y: 120 + idx * 198 }
    rawNodes.push({
      id: `sub-${c.port}`,
      type: 'card',
      position: pt,
      data: {
        role: 'client',
        status: cOnline ? 'online' : 'offline',
        title: c.name,
        subtitle: `127.0.0.1:${c.port}`,
        badge: cOnline ? '已连接' : '离线',
        meta: `累计接收广播 ${c.messages} 条`
      }
    })
  })

  // 2. 构建控制面与数据面连线（汇总聚焦时每侧仅留 1 个代表标签，绝不堆叠压卡）
  const rawEdges = []

  if (showControl) {
    // RegisterServer -> Callers (仅 idx===0 走顶边留标签；其余走左外缘入口防穿过卡片缝隙)
    consumers.forEach((c, idx) => {
      const cid = `consumer-${c.id}`
      const isFocusEdge = focusId === 'registry' || focusId === cid
      const showLabel = (focusId === cid) || (focusId === 'registry' && idx === 0) || (!focusId && idx === 0)
      rawEdges.push({
        id: `ctrl-reg-${cid}`,
        source: 'registry',
        sourceHandle: 's-left',
        target: cid,
        targetHandle: idx === 0 ? 't-top' : 't-left',
        type: 'smoothstep',
        label: showLabel ? '发现 / 推送' : '',
        animated: isFocusEdge,
        markerEnd: { type: MarkerType.ArrowClosed, color: '#4a7bd0', width: 13, height: 13 },
        style: {
          stroke: '#4a7bd0',
          strokeWidth: isFocusEdge ? 2 : 1.3,
          strokeDasharray: '5 4'
        },
        labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
        labelBgPadding: [5, 2],
        labelStyle: { fill: '#0842a0', fontSize: 11, fontWeight: 600 }
      })
    })

    // RPC Providers -> RegisterServer (点击注册中心时，左中轴与右外通道各自仅展示 1 个清晰代表标签)
    visibleRpc.forEach((n, idx) => {
      const col = idx % 2
      const rid = `rpc-${n.port}`
      const isOnline = Boolean(n.online)
      const isFocusEdge = focusId === 'registry' || focusId === rid
      const showRepLabel = (focusId === rid) || (focusId === 'registry' && (idx === 1 || idx === 2))
      rawEdges.push({
        id: `ctrl-${rid}-reg`,
        source: rid,
        sourceHandle: 's-right',
        target: 'registry',
        targetHandle: col === 0 ? 't-bottom' : 't-right',
        type: 'smoothstep',
        label: showRepLabel ? (isOnline ? '注册 / 30s心跳' : '备用待命') : '',
        animated: isOnline && isFocusEdge,
        markerEnd: isOnline ? { type: MarkerType.ArrowClosed, color: '#4a7bd0', width: 12, height: 12 } : undefined,
        style: {
          stroke: isOnline ? '#4a7bd0' : '#c2cad6',
          strokeWidth: isFocusEdge ? 2 : 1.15,
          strokeDasharray: '4 4'
        },
        labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
        labelBgPadding: [5, 2],
        labelStyle: { fill: '#0842a0', fontSize: 11, fontWeight: 600 }
      })
    })

    // TopicServer -> Clients (聚焦 TopicServer 时仅顶边留 1 个订阅控制标签)
    tclients.forEach((c, idx) => {
      const sid = `sub-${c.port}`
      const cOnline = Boolean(c.online)
      const isFocusEdge = focusId === 'topic-server' || focusId === sid
      const bottomSide = idx === 2
      const showLabel = (focusId === sid) || (focusId === 'topic-server' && idx === 0)
      rawEdges.push({
        id: `ctrl-ts-${sid}`,
        source: 'topic-server',
        sourceHandle: bottomSide ? 's-bottom' : 's-top',
        target: sid,
        targetHandle: bottomSide ? 't-bottom' : 't-top',
        type: 'default',
        label: showLabel ? '订阅控制' : '',
        style: {
          stroke: cOnline && tsOnline ? '#0284c7' : '#c2cad6',
          strokeWidth: isFocusEdge ? 1.9 : 1.15,
          strokeDasharray: '4 4'
        },
        labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
        labelBgPadding: [5, 2],
        labelStyle: { fill: '#0369a1', fontSize: 11, fontWeight: 600 }
      })
    })
  }

  if (showData) {
    const onlineRpcPorts = new Set(visibleRpc.filter(n => n.online).map(n => n.port))
    const rpcByPort = new Map(visibleRpc.map(n => [n.port, n]))

    // Callers -> RPC Providers (常态不堆砌文字，悬停或聚焦节点时展开调用次数标签)
    consumers.forEach((c, cIdx) => {
      const cid = `consumer-${c.id}`
      const targets = Array.isArray(c.targets) ? c.targets : []
      if (targets.length > 0) {
        targets.forEach(t => {
          if (!onlineRpcPorts.has(t.port)) return
          const rid = `rpc-${t.port}`
          const n = rpcByPort.get(t.port)
          const mode = n?.fault_mode || 'normal'
          const cooled = t.state === 'cooling_down' || t.state === 'pending_probe'
          const probing = t.state === 'probing'
          const isFocusEdge = focusId === cid || focusId === rid

          const stroke = cooled
            ? '#b3261e'
            : (probing || mode === 'slow')
              ? '#c57600'
              : mode === 'failing'
                ? '#b3261e'
                : '#137333'
          const width = cooled
            ? 1.4
            : Math.min(3.2, 1.5 + Math.log10(1 + (t.total_calls || 0)) * 0.45)

          let edgeLabel = ''
          if (isFocusEdge) {
            if (cooled) edgeLabel = '冷却隔离·绕行'
            else if (probing) edgeLabel = '限量探测'
            else if (t.total_calls > 0) edgeLabel = `调用↔返回 (${t.total_calls}次)`
          }

          rawEdges.push({
            id: `data-${cid}-${rid}`,
            source: cid,
            sourceHandle: 's-right',
            target: rid,
            targetHandle: 't-left',
            type: 'default',
            label: edgeLabel,
            animated: !cooled,
            markerStart: !cooled ? { type: MarkerType.Arrow, color: stroke, width: 11, height: 11 } : undefined,
            markerEnd: { type: MarkerType.ArrowClosed, color: stroke, width: 13, height: 13 },
            style: {
              stroke,
              strokeWidth: isFocusEdge ? Math.max(2.3, width) : width,
              strokeDasharray: cooled ? '5 4' : ''
            },
            labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
            labelBgPadding: [4, 2],
            labelStyle: { fill: stroke, fontSize: 11, fontWeight: 600 }
          })
        })
      } else if (cIdx === 0 || focusId === cid) {
        visibleRpc.filter(n => n.online).forEach((n, rIdx) => {
          const rid = `rpc-${n.port}`
          const isFocusEdge = focusId === cid || focusId === rid
          rawEdges.push({
            id: `data-cand-${cid}-${rid}`,
            source: cid,
            sourceHandle: 's-right',
            target: rid,
            targetHandle: 't-left',
            type: 'default',
            label: (isFocusEdge && rIdx === 0) ? 'LV 直连↔返回' : '',
            animated: true,
            markerEnd: { type: MarkerType.ArrowClosed, color: '#137333', width: 12, height: 12 },
            style: {
              stroke: '#137333',
              strokeWidth: isFocusEdge ? 2.1 : 1.4,
              strokeOpacity: focusId ? 0.9 : 0.6
            },
            labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
            labelBgPadding: [4, 2],
            labelStyle: { fill: '#137333', fontSize: 11, fontWeight: 600 }
          })
        })
      }
    })

    // TopicServer -> Clients (水平/扇形广播数据流，中线单独标出 Pub/Sub 推送)
    tclients.forEach((c, idx) => {
      const sid = `sub-${c.port}`
      const cOnline = Boolean(c.online)
      if (!cOnline || !tsOnline) return
      const isFocusEdge = focusId === 'topic-server' || focusId === sid
      const midIdx = tclients.length >= 2 ? 1 : 0
      const showDataLabel = (focusId === sid) || (!focusId && idx === midIdx) || (focusId === 'topic-server' && idx === midIdx)
      rawEdges.push({
        id: `data-ts-${sid}`,
        source: 'topic-server',
        sourceHandle: 's-right',
        target: sid,
        targetHandle: 't-left',
        type: 'default',
        label: showDataLabel ? 'Pub/Sub 推送' : '',
        animated: true,
        markerEnd: { type: MarkerType.ArrowClosed, color: '#0284c7', width: 13, height: 13 },
        style: {
          stroke: '#0284c7',
          strokeWidth: isFocusEdge ? 2.3 : 1.75
        },
        labelBgStyle: { fill: '#ffffff', fillOpacity: 0.96 },
        labelBgPadding: [4, 2],
        labelStyle: { fill: '#0369a1', fontSize: 11, fontWeight: 600 }
      })
    })
  }

  // 3. 聚焦透视计算（点击固定淡化无关卡片，悬停仅高亮连线与边标签）
  const activeNeighborIds = new Set()
  if (focusId) {
    activeNeighborIds.add(focusId)
    for (const e of rawEdges) {
      if (e.source === focusId) activeNeighborIds.add(e.target)
      if (e.target === focusId) activeNeighborIds.add(e.source)
    }
  }

  const finalNodes = rawNodes.map(n => ({
    ...n,
    data: {
      ...n.data,
      selected: sel === n.id,
      dimmed: Boolean(sel && !activeNeighborIds.has(n.id))
    }
  }))

  const finalEdges = rawEdges.map(e => {
    const connected = !focusId || e.source === focusId || e.target === focusId
    return {
      ...e,
      style: {
        ...e.style,
        opacity: connected ? 1 : (sel ? 0.14 : 0.28)
      }
    }
  })

  return { nodes: finalNodes, edges: finalEdges }
})

// 底部选中节点检查条详情
const inspectorInfo = computed(() => {
  const id = selectedId.value
  if (!id) return null

  if (id === 'registry') {
    const onlineCnt = props.nodes.filter(n => n.online).length
    return {
      kind: 'registry',
      title: 'RegisterServer 注册中心 (127.0.0.1:8081)',
      pillClass: 'pill-accent',
      pillText: '● 控制面在线',
      facts: [
        `活跃服务提供端 ${onlineCnt} 个`,
        `活跃服务调用端 ${effectiveConsumers.value.length} 个`,
        '30s 心跳保活 · 90s 超时自动剔除',
        '向所有已发现调用端推送 SERVICE_ONLINE / OFFLINE'
      ],
      actions: [{ label: '查看服务目录', type: 'primary', handler: () => emit('navigate', '/discovery') }]
    }
  }

  if (id === 'topic-server') {
    const tsOnline = Boolean(props.topicServer?.online)
    return {
      kind: 'topic',
      title: 'TopicServer 主题中心 (127.0.0.1:18086)',
      pillClass: tsOnline ? 'pill-ok' : 'pill-err',
      pillText: tsOnline ? '● Broker 在线' : '✕ 离线',
      facts: [
        `活跃公共主题 ${props.topicServer?.topic_count || 0} 个`,
        `在线连接客户端 ${(props.topicClients || []).filter(c => c.online).length} 个`,
        '标准 Broker 共享总线 · 任意客户端均可发布与订阅'
      ],
      actions: [{ label: '进入主题工作台', type: 'primary', handler: () => emit('navigate', '/topics') }]
    }
  }

  if (id.startsWith('consumer-')) {
    const cid = id.replace('consumer-', '')
    const c = effectiveConsumers.value.find(x => x.id === cid)
    if (!c) return null
    return {
      kind: 'consumer',
      title: `${c.label} (${c.id})`,
      pillClass: (c.cooling_count || 0) > 0 ? 'pill-warn' : 'pill-accent',
      pillText: (c.cooling_count || 0) > 0 ? `▲ 隔离 ${c.cooling_count} 节点` : '● 调用端就绪',
      facts: [
        `已发现方法 ${c.method_count || 0} 个`,
        `直连节点 ${c.host_count || 0} 台`,
        `累计调用 ${c.total_calls || 0} 次`,
        '独立维护服务发现缓存与 EWMA 自适应反馈窗口'
      ],
      actions: [
        { label: '发起 RPC 调试', type: 'primary', handler: () => emit('navigate', '/rpc') },
        { label: '重置该端反馈', type: 'default', handler: () => emit('reset-consumer', c.id) }
      ]
    }
  }

  if (id.startsWith('rpc-')) {
    const port = Number(id.replace('rpc-', ''))
    const n = props.nodes.find(x => x.port === port)
    if (!n) return null
    const modeText = !n.online ? '○ 备用待命' : n.fault_mode === 'failing' ? `✕ 故障注入 ${n.fail_rate}%` : n.fault_mode === 'slow' ? `▲ 慢节点 +${n.delay_ms}ms` : '● 健康在线'
    const pillClass = !n.online ? 'pill-idle' : n.fault_mode === 'failing' ? 'pill-err' : n.fault_mode === 'slow' ? 'pill-warn' : 'pill-ok'
    const methodsPreview = (n.methods || []).slice(0, 4).join(', ') + ((n.methods?.length || 0) > 4 ? ` 等 ${n.methods.length} 个` : '')
    const facts = n.online
      ? [
          n.pid ? `PID ${n.pid}` : '外部进程',
          `60s 吞吐 ${(n.qps_60s || 0).toFixed(1)} QPS`,
          `均耗 ${(n.avg_ms || 0).toFixed(2)} ms · P99 ${(n.p99_ms || 0).toFixed(2)} ms`,
          methodsPreview ? `方法: ${methodsPreview}` : `注册 ${n.method_count} 个方法`
        ]
      : ['备用槽位未拉起', '点击右侧「上线节点」可实时启动并向注册中心注册']
    const actions = []
    if (n.managed) {
      actions.push({
        label: n.online ? '下线节点' : '上线节点',
        type: n.online ? 'danger' : 'primary',
        plain: n.online,
        loading: props.busyPort === n.port,
        handler: () => emit('toggle-node', n)
      })
    }
    actions.push({ label: '去压测 / 故障注入', type: 'default', handler: () => emit('navigate', '/benchmark') })
    return {
      kind: 'rpc',
      title: `${n.label} (127.0.0.1:${n.port})`,
      pillClass,
      pillText: modeText,
      facts,
      actions
    }
  }

  if (id.startsWith('sub-')) {
    const port = Number(id.replace('sub-', ''))
    const c = (props.topicClients || []).find(x => x.port === port)
    if (!c) return null
    return {
      kind: 'sub',
      title: `订阅客户端 ${c.name} (:${c.port})`,
      pillClass: c.online ? 'pill-ok' : 'pill-err',
      pillText: c.online ? '● 已连接' : '✕ 离线',
      facts: [
        `累计收到广播消息 ${c.messages} 条`,
        '同时具备订阅接收与发布广播能力'
      ],
      actions: [{ label: '前往订阅管理', type: 'primary', handler: () => emit('navigate', '/topics') }]
    }
  }

  return null
})

function onNodeClick(evt) {
  const clicked = evt?.node?.id
  if (!clicked) return
  selectedId.value = selectedId.value === clicked ? null : clicked
}

function onNodeMouseEnter(evt) {
  const hovered = evt?.node?.id
  if (hovered) hoveredId.value = hovered
}

function onNodeMouseLeave() {
  hoveredId.value = null
}

function onPaneClick() {
  selectedId.value = null
  hoveredId.value = null
}

function onSelect3DNode(id) {
  selectedId.value = id
}

const principleDescription = computed(() => {
  switch (principleStep.value) {
    case 'register':
      return '① 服务启动后向 RegisterServer (:8081) 注册方法名、地址与 Schema，并每 30 秒发送保活心跳（90 秒超时未续约自动剔除）。'
    case 'discover':
      return '② 多个 RpcClient 服务调用端首次调用时向 RegisterServer 请求服务发现并缓存提供端列表，同时建立推送订阅；节点上下线实时广播 SERVICE_ONLINE / OFFLINE。'
    case 'rpc':
      return '③④ 调用端通过 MethodHost（EWMA 延迟 + 失败率 + 连续失败 + 在途数 + 新鲜度）选定最优提供端，经 LV 二进制帧直连 RpcRouter；响应带回 MsgId 并回写体检反馈。'
    case 'pubsub':
      return '⑤ TopicClient（Client-1~3）接入全局 TopicServer (:18086) Broker：公共主题由消息中心统一托管，各客户端均可在卡片内锁定自身身份发广播并实时订阅推送。'
    default:
      return '完整架构闭环：控制面（注册/心跳/发现推送）与数据面（客户端直连 RPC 双向调用、自适应选路绕行、Pub/Sub 广播）彻底解耦，点击上方步骤按钮可逐一高亮演示。'
  }
})

watch([() => props.nodes.length, showStandby, viewMode, layerFilter], () => {
  if (viewMode.value === '2d') {
    setTimeout(() => fitView({ padding: 0.12, duration: 240 }), 60)
  }
})
</script>

<template>
  <div>
    <div class="topo-switch-bar">
      <div class="topo-legend">
        <template v-if="viewMode !== 'principle'">
          <span class="leg-item"><i class="leg-line leg-data-ok"></i>数据面直连调用 / 返回</span>
          <span class="leg-item"><i class="leg-line leg-ctrl"></i>控制面注册 / 心跳 / 推送</span>
          <span class="leg-item"><i class="leg-line leg-cool"></i>冷却绕行 / 故障</span>
          <span class="leg-item"><i class="leg-dot" style="background: var(--accent-cyan)"></i>主题订阅广播</span>
        </template>
        <template v-else>
          <el-radio-group v-model="principleStep" size="small">
            <el-radio-button value="all">全部流程</el-radio-button>
            <el-radio-button value="register">① 注册与心跳</el-radio-button>
            <el-radio-button value="discover">② 发现与推送</el-radio-button>
            <el-radio-button value="rpc">③④ 直连调用与闭环</el-radio-button>
            <el-radio-button value="pubsub">⑤ Pub/Sub 广播</el-radio-button>
          </el-radio-group>
        </template>
      </div>

      <div class="topo-actions">
        <el-radio-group v-if="viewMode !== 'principle'" v-model="layerFilter" size="small">
          <el-radio-button value="all">全部关系</el-radio-button>
          <el-radio-button value="data">仅数据调用</el-radio-button>
          <el-radio-button value="control">仅控制注册</el-radio-button>
        </el-radio-group>
        <el-checkbox v-if="viewMode !== 'principle'" v-model="showStandby" size="small">
          备用槽位 (:8087~90)
        </el-checkbox>
        <el-radio-group v-model="viewMode" size="small">
          <el-radio-button value="2d">2D 实时拓扑</el-radio-button>
          <el-radio-button value="3d">3D 立体拓扑</el-radio-button>
          <el-radio-button value="principle">框架通信原理</el-radio-button>
        </el-radio-group>
      </div>
    </div>

    <!-- 模式 1: 2D 实时拓扑（双面正交 + 点击聚焦） -->
    <div v-if="viewMode === '2d'" ref="topo2dRef" class="topo2d-wrap">
      <VueFlow
        id="service-bus-topo"
        :nodes="flowElements.nodes"
        :edges="flowElements.edges"
        :fit-view-on-init="true"
        :min-zoom="0.35"
        :max-zoom="1.8"
        @node-click="onNodeClick"
        @node-mouse-enter="onNodeMouseEnter"
        @node-mouse-leave="onNodeMouseLeave"
        @pane-click="onPaneClick"
      >
        <template #node-card="nodeProps">
          <TopologyCardNode :data="nodeProps.data" />
        </template>
        <Background pattern-color="#d2d8e2" :gap="16" />
        <Controls position="bottom-left" />
      </VueFlow>
    </div>

    <!-- 模式 2: 3D 立体拓扑（垂直控制面 + 水平双向数据面） -->
    <Topology3D
      v-else-if="viewMode === '3d'"
      :nodes="nodes"
      :consumers="effectiveConsumers"
      :topic-server="topicServer"
      :topic-clients="topicClients"
      :show-standby="showStandby"
      :layer-filter="layerFilter"
      :selected-id="selectedId"
      @select-node="onSelect3DNode"
    />

    <!-- 模式 3: 框架通信原理图 -->
    <div v-else class="principle-wrap">
      <div class="principle-canvas">
        <svg class="principle-svg" viewBox="0 0 960 440" preserveAspectRatio="none" aria-hidden="true">
          <defs>
            <marker id="arr-blue" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto">
              <path d="M0,1 L7,4 L0,7 Z" fill="#0b57d0" />
            </marker>
            <marker id="arr-green" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto">
              <path d="M0,1 L7,4 L0,7 Z" fill="#137333" />
            </marker>
            <marker id="arr-cyan" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto">
              <path d="M0,1 L7,4 L0,7 Z" fill="#0284c7" />
            </marker>
          </defs>

          <!-- ① 服务注册 & 心跳 (RpcServer -> RegisterServer) -->
          <g :class="{ 'p-dim': principleStep !== 'all' && principleStep !== 'register' }">
            <path d="M 810 115 V 56 H 645" fill="none" stroke="#0b57d0" stroke-width="2" stroke-dasharray="6 4" marker-end="url(#arr-blue)" />
            <rect x="725" y="30" width="170" height="22" rx="4" fill="#ffffff" stroke="#c2d7fa" />
            <text x="810" y="45" text-anchor="middle" fill="#0842a0" font-size="11.5" font-weight="600">① 注册 Schema &amp; 30s 心跳</text>
          </g>

          <!-- ② 服务发现 & 上下线推送 (RegisterServer <-> RpcClient) -->
          <g :class="{ 'p-dim': principleStep !== 'all' && principleStep !== 'discover' }">
            <path d="M 315 56 H 150 V 115" fill="none" stroke="#0b57d0" stroke-width="2" stroke-dasharray="6 4" marker-end="url(#arr-blue)" />
            <rect x="65" y="30" width="170" height="22" rx="4" fill="#ffffff" stroke="#c2d7fa" />
            <text x="150" y="45" text-anchor="middle" fill="#0842a0" font-size="11.5" font-weight="600">② 服务发现 &amp; 上下线推送</text>
          </g>

          <!-- ③ LV 直连请求 (RpcClient -> RpcServer) -->
          <g :class="{ 'p-dim': principleStep !== 'all' && principleStep !== 'rpc' }">
            <path d="M 325 190 H 615" fill="none" stroke="#137333" stroke-width="2.5" marker-end="url(#arr-green)" />
            <rect x="372" y="162" width="198" height="22" rx="4" fill="#e6f4ea" stroke="#b7e1cd" />
            <text x="471" y="177" text-anchor="middle" fill="#137333" font-size="11.5" font-weight="600">③ LV 协议直连请求 (自适应选路)</text>

            <!-- ④ 响应唤醒 & 反馈闭环 (RpcServer -> RpcClient) -->
            <path d="M 615 235 H 325" fill="none" stroke="#0b57d0" stroke-width="2.2" marker-end="url(#arr-blue)" />
            <rect x="364" y="244" width="214" height="22" rx="4" fill="#edf2fa" stroke="#c2d7fa" />
            <text x="471" y="259" text-anchor="middle" fill="#0842a0" font-size="11.5" font-weight="600">④ MsgId 唤醒 Future + EWMA 反馈</text>
          </g>

          <!-- ⑤ Pub/Sub 主题广播 -->
          <g :class="{ 'p-dim': principleStep !== 'all' && principleStep !== 'pubsub' }">
            <path d="M 310 374 H 345" fill="none" stroke="#0284c7" stroke-width="2.2" marker-end="url(#arr-cyan)" />
            <path d="M 615 374 H 650" fill="none" stroke="#0284c7" stroke-width="2.2" marker-end="url(#arr-cyan)" />
            <rect x="290" y="406" width="380" height="22" rx="4" fill="#ffffff" stroke="#bae6fd" />
            <text x="480" y="421" text-anchor="middle" fill="#0369a1" font-size="11.5" font-weight="600">⑤ 全局公共主题托管 → 多端广播发布 &amp; TopicServer 实时推送</text>
          </g>
        </svg>

        <!-- 中心：RegisterServer -->
        <div class="p-box p-reg" :class="{ 'p-dim': principleStep === 'rpc' || principleStep === 'pubsub' }">
          <div class="p-box-title">RegisterServer (:8081)</div>
          <div class="p-box-items">PDManager · Provider/Discoverer 管理 · 90s 超时剔除 · MySQL</div>
        </div>

        <!-- 左侧：RpcClient -->
        <div class="p-box p-client" :class="{ 'p-dim': principleStep === 'register' || principleStep === 'pubsub' }">
          <div class="p-box-head">RpcClient（多服务调用端）</div>
          <div class="p-mod">Discoverer：发现缓存 &amp; 上下线回调</div>
          <div class="p-mod p-mod-accent">MethodHost：EWMA 延迟 · 失败率 · 冷却/探测锁</div>
          <div class="p-mod">Requestor：UUID 映射 Sync / Future / Callback</div>
          <div class="p-mod">MuduoClient：非阻塞长连接池（2s 超时保护）</div>
        </div>

        <!-- 右侧：RpcServer -->
        <div class="p-box p-server" :class="{ 'p-dim': principleStep === 'discover' || principleStep === 'pubsub' }">
          <div class="p-box-head">RpcServer 服务提供端 (:8083~:8090)</div>
          <div class="p-mod">RegistryClient：自动注册 + 30s 定时心跳</div>
          <div class="p-mod">LVProtocal：定长包头 + 帧长上限防御</div>
          <div class="p-mod">RpcRouter：VType 强类型参数/返回值校验</div>
          <div class="p-mod">Collector &amp; FaultInjector：60s 窗口指标 + 故障演练</div>
        </div>

        <!-- 底部：Topic Pub/Sub -->
        <div class="p-pubsub-row" :class="{ 'p-dim': principleStep !== 'all' && principleStep !== 'pubsub' }">
          <div class="p-topic-box">TopicClient 发布端 / 订阅端 (:19001~03)</div>
          <div class="p-topic-box p-topic-broker">TopicServer Broker (:18086) · TopicManager</div>
          <div class="p-topic-box">已订阅客户端同屏实时接收</div>
        </div>
      </div>
    </div>

    <!-- 底部交互检查条（Inspector Bar） -->
    <div class="topo-inspector">
      <template v-if="viewMode === 'principle'">
        <div class="inspector-left">
          <span class="status-pill pill-accent">通信原理</span>
          <span class="inspector-summary">{{ principleDescription }}</span>
        </div>
      </template>
      <template v-else-if="inspectorInfo">
        <div class="inspector-left">
          <strong class="inspector-title">{{ inspectorInfo.title }}</strong>
          <span class="status-pill" :class="inspectorInfo.pillClass">{{ inspectorInfo.pillText }}</span>
          <span v-for="(fact, i) in inspectorInfo.facts" :key="i" class="inspector-fact tabular">{{ fact }}</span>
        </div>
        <div class="inspector-actions">
          <el-button
            v-for="(act, idx) in inspectorInfo.actions"
            :key="idx"
            size="small"
            :type="act.type || 'default'"
            :plain="act.plain"
            :loading="act.loading"
            @click="act.handler"
          >
            {{ act.label }}
          </el-button>
          <el-button size="small" link @click="selectedId = null">取消聚焦</el-button>
        </div>
      </template>
      <template v-else>
        <div class="inspector-left">
          <span class="status-pill pill-idle">● 交互提示</span>
          <span class="inspector-summary">
            悬停可预览边线协议详情；点击任意节点可淡化无关路径、固定聚焦并查看实时负载与快捷操作。
          </span>
        </div>
        <span class="mono tabular inspector-hint-right">
          {{ effectiveConsumers.length }} 服务调用端 · {{ nodes.filter(n => n.online).length }} 服务提供端
        </span>
      </template>
    </div>
  </div>
</template>

<style scoped>
.topo-switch-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 0.75rem;
  padding: 0.6875rem 1.25rem;
  border-block-end: 1px solid var(--border-hairline);
  background: var(--bg-surface);
}

.topo-legend {
  display: flex;
  align-items: center;
  gap: 0.875rem;
  flex-wrap: wrap;
  font-size: 0.8125rem;
  color: var(--text-secondary);
}

.leg-item {
  display: inline-flex;
  align-items: center;
  gap: 0.375rem;
}

.leg-dot {
  width: 0.5rem;
  height: 0.5rem;
  border-radius: 50%;
  display: inline-block;
}

.leg-line {
  width: 1rem;
  height: 0;
  display: inline-block;
}

.leg-data-ok {
  border-top: 2px solid var(--status-ok);
}

.leg-ctrl {
  border-top: 2px dashed #4a7bd0;
}

.leg-cool {
  border-top: 2px dashed var(--status-err);
}

.topo-actions {
  display: flex;
  align-items: center;
  gap: 0.75rem;
  flex-wrap: wrap;
}

.topo2d-wrap {
  width: 100%;
  height: 600px;
  background: var(--bg-subtle);
  overflow: hidden;
}

.topo2d-wrap :deep(.vue-flow__controls) {
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  box-shadow: var(--shadow-raised);
  overflow: hidden;
}

.topo2d-wrap :deep(.vue-flow__controls-button) {
  background: var(--bg-surface);
  border-bottom-color: var(--border-hairline);
  color: var(--text-secondary);
}

.topo2d-wrap :deep(.vue-flow__controls-button:hover) {
  background: var(--bg-subtle);
}

/* 原理架构视图 */
.principle-wrap {
  padding: 1rem 1.25rem;
  background: var(--bg-subtle);
  overflow-x: hidden;
}

.principle-canvas {
  position: relative;
  width: 100%;
  height: 27.5rem;
  margin-inline: auto;
  max-width: 60rem;
}

.principle-svg {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  pointer-events: none;
}

.p-dim {
  opacity: 0.22;
  transition: opacity 0.18s ease;
}

.p-box {
  position: absolute;
  background: var(--bg-surface);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  box-shadow: var(--shadow-raised);
  padding: 0.625rem 0.75rem;
  transition: opacity 0.18s ease;
}

.p-reg {
  left: 50%;
  top: 0.25rem;
  transform: translateX(-50%);
  width: 31%;
  min-width: 14rem;
  max-width: 19rem;
  border-top: 3px solid var(--accent-ink);
  text-align: center;
}

.p-box-title {
  font-size: 0.875rem;
  font-weight: 600;
  color: var(--text-primary);
}

.p-box-items {
  font-size: 0.78125rem;
  color: var(--text-secondary);
  margin-top: 0.125rem;
}

.p-client {
  left: 1rem;
  top: 7.25rem;
  width: 32%;
  max-width: 19rem;
  border-top: 3px solid var(--accent);
}

.p-server {
  right: 1rem;
  top: 7.25rem;
  width: 32%;
  max-width: 19.5rem;
  border-top: 3px solid var(--status-ok);
}

.p-box-head {
  font-size: 0.875rem;
  font-weight: 600;
  color: var(--text-primary);
  margin-bottom: 0.4375rem;
}

.p-mod {
  font-size: 0.78125rem;
  color: var(--text-secondary);
  background: var(--bg-subtle);
  border: 1px solid var(--border-hairline);
  border-radius: 5px;
  padding: 0.25rem 0.5rem;
  margin-bottom: 0.3125rem;
}

.p-mod:last-child {
  margin-bottom: 0;
}

.p-mod-accent {
  background: var(--accent-soft);
  border-color: #a8c7fa;
  color: var(--accent-ink);
  font-weight: 600;
}

.p-pubsub-row {
  position: absolute;
  left: 1rem;
  right: 1rem;
  bottom: 2.4rem;
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 0.875rem;
  transition: opacity 0.18s ease;
}

.p-topic-box {
  flex: 1;
  background: var(--bg-surface);
  border: 1px solid #bae6fd;
  border-radius: 6px;
  padding: 0.4375rem 0.625rem;
  font-size: 0.8125rem;
  font-weight: 500;
  color: var(--text-primary);
  text-align: center;
}

.p-topic-broker {
  border-top: 2.5px solid var(--accent-cyan);
  font-weight: 600;
}

/* 底部交互检查条 */
.topo-inspector {
  padding: 0.75rem 1.25rem;
  border-block-start: 1px solid var(--border-hairline);
  background: var(--bg-surface);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.75rem 1rem;
  flex-wrap: wrap;
}

.inspector-left {
  display: flex;
  align-items: center;
  gap: 0.625rem 0.875rem;
  flex-wrap: wrap;
  min-inline-size: 0;
  flex: 1 1 24rem;
}

.inspector-title {
  font-size: 0.90625rem;
  font-weight: 600;
  color: var(--text-primary);
}

.inspector-fact {
  font-size: 0.8125rem;
  color: var(--text-secondary);
}

.inspector-fact + .inspector-fact::before {
  content: "·";
  margin-inline-end: 0.5rem;
  color: var(--text-muted);
}

.inspector-summary {
  font-size: 0.84375rem;
  color: var(--text-secondary);
}

.inspector-actions {
  display: flex;
  align-items: center;
  gap: 0.5rem;
  flex-shrink: 0;
}

.inspector-hint-right {
  font-size: 0.8125rem;
  color: var(--text-muted);
}
</style>
