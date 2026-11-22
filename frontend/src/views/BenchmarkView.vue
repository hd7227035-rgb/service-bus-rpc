<script setup>
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { api } from '../api'
import { buildParamsFromSchema, formatAgeMs } from '../utils/params'
import EChartBox from '../components/EChartBox.vue'

const COMPARE_STORAGE_KEY = 'service_bus_compare_results_v2'

const methods = ref([])
const faultNodes = ref([])
const feedbackRows = ref([])
const historyRecords = ref([])

const method = ref('add')
const paramsText = ref('{\n  "a": 12,\n  "b": 30\n}')
const callType = ref('sync')
const routing = ref('adaptive')
const mode = ref('duration') // 'duration' | 'requests'
const concurrency = ref(32)
const totalRequests = ref(10000)
const durationSeconds = ref(10)
const useLogLatency = ref(false)

const statusData = ref({ running: false, completed: 0, total: 0, progress: 0, timeline: [], report: null })
const lastReport = ref(null)
const comparing = ref(false)
const compareStepLabel = ref('')
const compareResults = ref([])

let pollTimer = null
let fbTimer = null

const selectedMeta = computed(() => methods.value.find(m => m.method === method.value))

watch(method, (val) => {
  if (val) paramsText.value = buildParamsFromSchema(val, methods.value)
})

function loadSavedCompare() {
  try {
    const raw = sessionStorage.getItem(COMPARE_STORAGE_KEY)
    if (raw) {
      const parsed = JSON.parse(raw)
      if (Array.isArray(parsed)) compareResults.value = parsed
    }
  } catch {
    // 忽略损坏缓存
  }
}

function saveCompare() {
  try {
    sessionStorage.setItem(COMPARE_STORAGE_KEY, JSON.stringify(compareResults.value))
  } catch {
    // 忽略存储配额限制
  }
}

function applyPreset(kind) {
  if (kind === 'sustained_high') {
    mode.value = 'duration'
    concurrency.value = 32
    durationSeconds.value = 10
    ElMessage.info('已套用：32 并发线程 × 持续 10 秒实时高压模式')
  } else if (kind === 'extreme_req') {
    mode.value = 'requests'
    concurrency.value = 64
    totalRequests.value = 30000
    ElMessage.info('已套用：64 并发线程 × 30,000 请求极限吞吐模式')
  } else if (kind === 'normal_req') {
    mode.value = 'requests'
    concurrency.value = 16
    totalRequests.value = 5000
    ElMessage.info('已套用：16 并发线程 × 5,000 请求常规压测模式')
  } else if (kind === 'compare_fast') {
    mode.value = 'duration'
    concurrency.value = 16
    durationSeconds.value = 4
    ElMessage.info('已套用：16 并发 × 每策略 4 秒快速对照实验模式')
  }
}

async function loadMeta() {
  try {
    const [m, f, h, fb, st] = await Promise.all([
      api.getMethods(),
      api.getFaultNodes(),
      api.getBenchmarkHistory(),
      api.getRoutingFeedback(),
      api.getBenchmarkStatus()
    ])
    methods.value = m.methods || []
    if (methods.value.length) {
      if (!methods.value.find(x => x.method === method.value)) {
        method.value = methods.value[0].method
      }
      paramsText.value = buildParamsFromSchema(method.value, methods.value)
    }
    faultNodes.value = f.nodes || []
    historyRecords.value = h.records || []
    feedbackRows.value = fb.feedback || []
    statusData.value = st
    if (st.report) lastReport.value = st.report
  } catch (e) {
    ElMessage.error(`初始化压测台失败: ${e.message}`)
  }
}

async function refreshFeedback() {
  try {
    const fb = await api.getRoutingFeedback()
    feedbackRows.value = fb.feedback || []
  } catch {
    // 静默忽略轮询异常
  }
}

onMounted(() => {
  loadSavedCompare()
  loadMeta()
  fbTimer = setInterval(refreshFeedback, 1500)
})

onUnmounted(() => {
  clearInterval(pollTimer)
  clearInterval(fbTimer)
})

async function setNodeMode(port, targetMode) {
  // 慢节点设定 +35ms 延迟，避免单连接下排队过久超时，同时仍比 0.3ms 正常节点慢 100 倍以上
  const payload = targetMode === 'slow'
    ? { delay_ms: 35, fail_rate: 0 }
    : targetMode === 'failing'
      ? { delay_ms: 5, fail_rate: 80 }
      : { delay_ms: 0, fail_rate: 0 }
  try {
    await api.setFaultNode(port, payload)
    const f = await api.getFaultNodes()
    faultNodes.value = f.nodes || []
    ElMessage.success(`节点 127.0.0.1:${port} 已切换为「${targetMode === 'slow' ? '慢节点 +35ms' : targetMode === 'failing' ? '故障节点 80%失败' : '健康正常'}」`)
  } catch (e) {
    ElMessage.error(e.message)
  }
}

async function handleResetRouting() {
  try {
    await api.resetRouting()
    await refreshFeedback()
    ElMessage.success('已清空客户端本地选路反馈与计数基线')
  } catch (e) {
    ElMessage.error(e.message)
  }
}

async function handleStopBenchmark() {
  try {
    await api.stopBenchmark()
    ElMessage.info('已发送停止信号，正在汇总已完成样本...')
  } catch (e) {
    ElMessage.error(e.message)
  }
}

function waitForFinish() {
  return new Promise((resolve, reject) => {
    const tick = async () => {
      try {
        const st = await api.getBenchmarkStatus()
        statusData.value = st
        if (st.report) lastReport.value = st.report
        if (!st.running) {
          clearInterval(pollTimer)
          pollTimer = null
          resolve(st.report)
        }
      } catch (e) {
        clearInterval(pollTimer)
        pollTimer = null
        reject(e)
      }
    }
    clearInterval(pollTimer)
    pollTimer = setInterval(tick, 250)
  })
}

async function runSingleBenchmark() {
  let args
  try {
    args = JSON.parse(paramsText.value)
  } catch (e) {
    return ElMessage.error(`参数 JSON 格式错误: ${e.message}`)
  }
  try {
    await api.startBenchmark({
      experiment_name: `${mode.value === 'duration' ? '持续高压' : '总量压测'}-${routing.value}`,
      method: method.value,
      params: args,
      callType: callType.value,
      routing: routing.value,
      mode: mode.value,
      concurrency: concurrency.value,
      totalRequests: totalRequests.value,
      durationSeconds: durationSeconds.value,
      resetBeforeRun: false
    })
    const report = await waitForFinish()
    if (report) lastReport.value = report
    const [h, fb] = await Promise.all([api.getBenchmarkHistory(), api.getRoutingFeedback()])
    historyRecords.value = h.records || []
    feedbackRows.value = fb.feedback || []
    ElMessage.success('高并发压测完成！')
  } catch (e) {
    ElMessage.error(e.message)
  }
}

async function runCompareExperiment() {
  let args
  try {
    args = JSON.parse(paramsText.value)
  } catch (e) {
    return ElMessage.error(`参数 JSON 格式错误: ${e.message}`)
  }
  comparing.value = true
  const collected = []
  const strategies = [
    { key: 'round_robin', label: '轮询 (RR)' },
    { key: 'random', label: '随机 (Random)' },
    { key: 'least_used', label: '最少调用 (LU)' },
    { key: 'adaptive', label: '自适应 (Adaptive)' }
  ]
  try {
    for (let i = 0; i < strategies.length; ++i) {
      const s = strategies[i]
      compareStepLabel.value = `正在测试 (${i + 1}/4): ${s.label}`
      await api.startBenchmark({
        experiment_name: `四策略对照-${s.key}`,
        method: method.value,
        params: args,
        callType: callType.value,
        routing: s.key,
        mode: mode.value,
        concurrency: concurrency.value,
        totalRequests: totalRequests.value,
        durationSeconds: Math.min(durationSeconds.value, 15),
        resetBeforeRun: true
      })
      const report = await waitForFinish()
      if (report) {
        lastReport.value = report
        collected.push({ ...report, label: s.label })
        compareResults.value = [...collected]
        saveCompare()
      }
    }
    const [h, fb] = await Promise.all([api.getBenchmarkHistory(), api.getRoutingFeedback()])
    historyRecords.value = h.records || []
    feedbackRows.value = fb.feedback || []
    ElMessage.success('四策略公平对照实验全部完成（每轮均已重置基线）！')
  } catch (e) {
    ElMessage.error(`对照实验中断: ${e.message}`)
  } finally {
    comparing.value = false
    compareStepLabel.value = ''
  }
}

// 1. 实时 QPS & 延迟时序曲线（科研白底风格）
const activeTimeline = computed(() => {
  if (statusData.value?.running && Array.isArray(statusData.value.timeline) && statusData.value.timeline.length) {
    return statusData.value.timeline
  }
  if (Array.isArray(lastReport.value?.timeline) && lastReport.value.timeline.length) {
    return lastReport.value.timeline
  }
  return []
})

const liveQpsOption = computed(() => {
  const pts = activeTimeline.value
  if (!pts.length) return null
  return {
    backgroundColor: '#ffffff',
    tooltip: { trigger: 'axis' },
    legend: { top: 4, data: ['实时吞吐量 (QPS)'] },
    grid: { left: 58, right: 20, top: 36, bottom: 32 },
    xAxis: {
      type: 'category',
      name: '时间(s)',
      nameLocation: 'middle',
      nameGap: 20,
      data: pts.map(p => `${p.elapsed_s}s`),
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: {
      type: 'value',
      name: 'QPS',
      splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
    },
    series: [
      {
        name: '实时吞吐量 (QPS)',
        type: 'line',
        smooth: 0.25,
        showSymbol: false,
        lineStyle: { width: 2.5, color: '#2563eb' },
        areaStyle: { color: 'rgba(37, 99, 235, 0.10)' },
        data: pts.map(p => Number(p.qps.toFixed(1)))
      }
    ]
  }
})

const liveLatencyOption = computed(() => {
  const pts = activeTimeline.value
  if (!pts.length) return null
  return {
    backgroundColor: '#ffffff',
    tooltip: { trigger: 'axis' },
    legend: { top: 4, data: ['瞬时平均延迟 (ms)'] },
    grid: { left: 54, right: 20, top: 36, bottom: 32 },
    xAxis: {
      type: 'category',
      name: '时间(s)',
      nameLocation: 'middle',
      nameGap: 20,
      data: pts.map(p => `${p.elapsed_s}s`),
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: {
      type: 'value',
      name: 'ms',
      splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
    },
    series: [
      {
        name: '瞬时平均延迟 (ms)',
        type: 'line',
        smooth: 0.25,
        showSymbol: false,
        lineStyle: { width: 2.5, color: '#dc2626' },
        areaStyle: { color: 'rgba(220, 38, 38, 0.08)' },
        data: pts.map(p => Number(p.avg_ms.toFixed(2)))
      }
    ]
  }
})

// 辅助：将毫秒值映射到以 0.1ms 为底的对数坐标，避免 ECharts 原生 log 柱图在 <1ms 时向下倒挂
function toLogPlot(ms) {
  return Number((Math.log10(Math.max(0.1, Number(ms) || 0.1)) + 1).toFixed(4))
}

function formatLogAxisTick(v) {
  const map = { 0: '0.1', 1: '1', 2: '10', 3: '100', 4: '1k', 5: '10k' }
  return map[v] ?? ''
}

function formatCompactTick(v) {
  if (v >= 10000) return `${Number((v / 1000).toFixed(0))}k`
  if (v >= 1000) return `${Number((v / 1000).toFixed(1))}k`
  return String(v)
}

function wrapStrategyLabel(item) {
  const key = item?.routing || ''
  if (key === 'round_robin') return '轮询\n(RR)'
  if (key === 'random') return '随机\n(Random)'
  if (key === 'least_used') return '最少调用\n(LU)'
  if (key === 'adaptive') return '自适应\n(Adaptive)'
  return item?.label || key
}

// 2. 单次压测：延迟分位柱状图（带柱顶数值标签 & 无倒挂对数坐标）
const latencyChartOption = computed(() => {
  const r = lastReport.value
  if (!r) return null
  const rawVals = [r.min_ms, r.avg_ms, r.p50_ms, r.p90_ms, r.p95_ms, r.p99_ms, r.max_ms]
    .map(v => Number((v || 0).toFixed(2)))
  const isLog = useLogLatency.value
  const plotData = rawVals.map(raw => ({
    value: isLog ? toLogPlot(raw) : raw,
    raw
  }))
  const maxLog = isLog ? Math.max(2, Math.ceil(Math.max(...plotData.map(d => d.value)))) : undefined
  return {
    backgroundColor: '#ffffff',
    tooltip: {
      trigger: 'axis',
      formatter: (items) => `${items[0].name}: <b>${items[0].data.raw} ms</b>`
    },
    grid: { left: 48, right: 16, top: 30, bottom: 28 },
    xAxis: {
      type: 'category',
      data: ['Min', 'Avg', 'P50', 'P90', 'P95', 'P99', 'Max'],
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: isLog
      ? {
          type: 'value',
          min: 0,
          max: maxLog,
          interval: 1,
          name: 'ms(log)',
          axisLabel: { formatter: formatLogAxisTick },
          splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
        }
      : {
          type: 'value',
          name: 'ms',
          splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
        },
    series: [
      {
        type: 'bar',
        barMaxWidth: 34,
        label: {
          show: true,
          position: 'top',
          fontSize: 11,
          color: '#334155',
          formatter: (p) => String(p.data.raw)
        },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (p.dataIndex >= 5 ? '#dc2626' : p.dataIndex >= 3 ? '#d97706' : '#2563eb')
        },
        data: plotData
      }
    ]
  }
})

// 3. 单次压测：节点流量分担横向条形图（零截断，刻度使用 k 简写不粘连）
const distChartOption = computed(() => {
  const dist = lastReport.value?.distribution
  if (!dist) return null
  const entries = Object.entries(dist)
    .map(([node, stat]) => ({
      node,
      portLabel: node.includes(':') ? `:${node.split(':').pop()}` : node,
      total: typeof stat === 'object' ? stat.total : stat,
      succeeded: typeof stat === 'object' ? stat.succeeded : stat
    }))
    .sort((a, b) => a.portLabel.localeCompare(b.portLabel))
  if (!entries.length) return null
  const grandTotal = entries.reduce((s, e) => s + e.total, 0) || 1
  return {
    backgroundColor: '#ffffff',
    tooltip: {
      trigger: 'axis',
      axisPointer: { type: 'shadow' },
      formatter: (items) => {
        const idx = items[0].dataIndex
        const e = entries[idx]
        return `<b>${e.node}</b><br/>分配请求: ${e.total} 次 (${((e.total / grandTotal) * 100).toFixed(1)}%)<br/>成功: ${e.succeeded} 次`
      }
    },
    grid: { left: 54, right: 92, top: 16, bottom: 26 },
    xAxis: {
      type: 'value',
      splitNumber: 3,
      axisLabel: { formatter: formatCompactTick, fontSize: 11, color: '#64748b' },
      splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
    },
    yAxis: {
      type: 'category',
      data: entries.map(e => e.portLabel),
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 22,
        itemStyle: { color: '#0ea5e9', borderRadius: [0, 4, 4, 0] },
        label: {
          show: true,
          position: 'right',
          fontSize: 11,
          color: '#334155',
          formatter: (p) => `${formatCompactTick(p.value)} (${((p.value / grandTotal) * 100).toFixed(1)}%)`
        },
        data: entries.map(e => e.total)
      }
    ]
  }
})

// 4. 科研白底三联图：彻底解耦 QPS / 延迟 / 成功率，两行 X 轴标签零拥挤
const compareQpsOption = computed(() => {
  if (!compareResults.value.length) return null
  return {
    backgroundColor: '#ffffff',
    title: { text: '① 系统吞吐量对比 (QPS，越高越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#0f172a' } },
    tooltip: { trigger: 'axis', formatter: (items) => `${items[0].name.replace('\n', ' ')}<br/>QPS: <b>${items[0].value} req/s</b>` },
    grid: { left: 52, right: 16, top: 44, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#334155' },
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: {
      type: 'value',
      name: 'req/s',
      splitNumber: 4,
      axisLabel: { formatter: formatCompactTick },
      splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 36,
        label: {
          show: true,
          position: 'top',
          fontSize: 11,
          fontWeight: 600,
          color: '#1e293b',
          formatter: (p) => (p.value >= 1000 ? `${(p.value / 1000).toFixed(1)}k` : String(p.value))
        },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (compareResults.value[p.dataIndex]?.routing === 'adaptive' ? '#059669' : '#3b82f6')
        },
        data: compareResults.value.map(x => Number(x.qps.toFixed(1)))
      }
    ]
  }
})

const compareLatencyOption = computed(() => {
  if (!compareResults.value.length) return null
  const isLog = useLogLatency.value
  const avgData = compareResults.value.map(x => {
    const raw = Number(x.avg_ms.toFixed(2))
    return { value: isLog ? toLogPlot(raw) : raw, raw }
  })
  const p99Data = compareResults.value.map(x => {
    const raw = Number(x.p99_ms.toFixed(2))
    return { value: isLog ? toLogPlot(raw) : raw, raw }
  })
  const maxLog = isLog
    ? Math.max(2, Math.ceil(Math.max(...avgData.map(d => d.value), ...p99Data.map(d => d.value))))
    : undefined
  return {
    backgroundColor: '#ffffff',
    title: { text: '② 平均与尾部延迟对比 (ms，越低越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#0f172a' } },
    tooltip: {
      trigger: 'axis',
      formatter: (items) => {
        const title = items[0].name.replace('\n', ' ')
        return [title, ...items.map(it => `${it.marker}${it.seriesName}: <b>${it.data.raw} ms</b>`)].join('<br/>')
      }
    },
    legend: { top: 28, data: ['Avg 延迟', 'P99 延迟'], textStyle: { fontSize: 11 } },
    grid: { left: 48, right: 16, top: 60, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#334155' },
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: isLog
      ? {
          type: 'value',
          min: 0,
          max: maxLog,
          interval: 1,
          name: 'ms(log)',
          axisLabel: { formatter: formatLogAxisTick },
          splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
        }
      : {
          type: 'value',
          name: 'ms',
          splitNumber: 4,
          splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
        },
    series: [
      {
        name: 'Avg 延迟',
        type: 'bar',
        barMaxWidth: 20,
        barGap: '18%',
        label: { show: true, position: 'top', fontSize: 10, color: '#475569', formatter: (p) => String(p.data.raw) },
        itemStyle: { color: '#f59e0b', borderRadius: [4, 4, 0, 0] },
        data: avgData
      },
      {
        name: 'P99 延迟',
        type: 'bar',
        barMaxWidth: 20,
        label: { show: true, position: 'top', fontSize: 10, color: '#991b1b', formatter: (p) => String(p.data.raw) },
        itemStyle: { color: '#ef4444', borderRadius: [4, 4, 0, 0] },
        data: p99Data
      }
    ]
  }
})

const compareSuccessOption = computed(() => {
  if (!compareResults.value.length) return null
  return {
    backgroundColor: '#ffffff',
    title: { text: '③ 调用成功率对比 (%，越高越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#0f172a' } },
    tooltip: { trigger: 'axis', formatter: (items) => `${items[0].name.replace('\n', ' ')}<br/>成功率: <b>${items[0].value}%</b>` },
    grid: { left: 46, right: 16, top: 44, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#334155' },
      axisLine: { lineStyle: { color: '#94a3b8' } }
    },
    yAxis: { type: 'value', min: 0, max: 100, interval: 25, name: '%', splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } } },
    series: [
      {
        type: 'bar',
        barMaxWidth: 36,
        label: { show: true, position: 'top', fontSize: 11, fontWeight: 600, formatter: '{c}%', color: '#065f46' },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (compareResults.value[p.dataIndex]?.success_rate >= 99 ? '#10b981' : '#f97316')
        },
        data: compareResults.value.map(x => Number((x.success_rate ?? 0).toFixed(2)))
      }
    ]
  }
})

function stateLabel(state) {
  if (state === 'healthy') return { text: '健康 (Healthy)', type: 'success' }
  if (state === 'pending_probe') return { text: '待探测 (PendingProbe)', type: 'warning' }
  if (state === 'cooling_down') return { text: '冷却隔离 (CoolingDown)', type: 'danger' }
  if (state === 'probing') return { text: '限量探测中 (Probing)', type: 'primary' }
  return { text: state, type: 'info' }
}
</script>

<template>
  <div>
    <div class="page-header">
      <div>
        <h1 class="page-title">高并发压力测试与自适应选路对照实验</h1>
        <p class="page-subtitle">支持持续时间高压与总量吞吐双模式、200ms 实时采样曲线及科研论文级四策略对照报表</p>
      </div>
      <el-space>
        <el-button @click="handleResetRouting">重置选路反馈基线</el-button>
        <el-button @click="loadMeta">刷新节点与历史</el-button>
      </el-space>
    </div>

    <!-- 1. 实验环境：演示节点故障/延迟注入 -->
    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">对照实验环境控制：在线服务节点延迟与故障注入（自动发现 8083..8099 节点）</span>
          <span style="font-size: 12px; color: #64748b;">建议将其中 1 个副本（如 :8085）设为慢节点或高故障后，点击下方“一键四策略对照实验”</span>
        </div>
      </template>
      <el-empty v-if="!faultNodes.length" description="暂无可控制的在线演示节点" :image-size="48" />
      <el-row v-else :gutter="12">
        <el-col v-for="node in faultNodes" :key="node.port" :xs="24" :sm="12" :lg="6" style="margin-bottom: 8px;">
          <div class="fault-box">
            <div class="fault-head">
              <b class="mono">127.0.0.1:{{ node.port }}</b>
              <el-tag size="small" :type="node.mode === 'normal' ? 'success' : node.mode === 'slow' ? 'warning' : 'danger'">
                {{ node.mode === 'normal' ? '正常' : node.mode === 'slow' ? `+${node.delay_ms}ms 慢节点` : `${node.fail_rate}% 故障` }}
              </el-tag>
            </div>
            <el-button-group size="small" style="width: 100%; display: flex;">
              <el-button style="flex: 1;" :type="node.mode === 'normal' ? 'success' : 'default'" @click="setNodeMode(node.port, 'normal')">正常</el-button>
              <el-button style="flex: 1;" :type="node.mode === 'slow' ? 'warning' : 'default'" @click="setNodeMode(node.port, 'slow')">慢节点</el-button>
              <el-button style="flex: 1;" :type="node.mode === 'failing' ? 'danger' : 'default'" @click="setNodeMode(node.port, 'failing')">高故障</el-button>
            </el-button-group>
          </div>
        </el-col>
      </el-row>
    </el-card>

    <!-- 2. 压测配置与单次结果 -->
    <el-row :gutter="16">
      <el-col :xs="24" :lg="9">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">高并发压测参数配置</span>
              <el-tag size="small" type="primary" effect="plain">双模式支持</el-tag>
            </div>
          </template>

          <div style="margin-bottom: 12px;">
            <div style="font-size: 12px; color: #64748b; margin-bottom: 6px;">快捷高压场景预设：</div>
            <el-space wrap :size="6">
              <el-button size="small" plain @click="applyPreset('sustained_high')">32线程×持续10秒</el-button>
              <el-button size="small" plain @click="applyPreset('extreme_req')">64线程×30000次</el-button>
              <el-button size="small" plain @click="applyPreset('normal_req')">16线程×5000次</el-button>
              <el-button size="small" plain @click="applyPreset('compare_fast')">4秒快速对照</el-button>
            </el-space>
          </div>

          <el-form label-position="top" @submit.prevent>
            <el-form-item label="目标服务方法（自动读取 Schema，支持任何新注册方法）">
              <el-select v-model="method" style="width: 100%;" filterable>
                <el-option v-for="m in methods" :key="m.method" :label="m.method" :value="m.method" />
              </el-select>
            </el-form-item>

            <div v-if="selectedMeta?.parameters?.length" style="margin-bottom: 10px;">
              <el-space wrap :size="4">
                <span style="font-size: 11px; color: #64748b;">参数契约:</span>
                <el-tag v-for="p in selectedMeta.parameters" :key="p.name" size="small" type="info">
                  {{ p.name }}: {{ p.type }}
                </el-tag>
              </el-space>
            </div>

            <el-form-item label="压测驱动模式">
              <el-radio-group v-model="mode" size="small" style="width: 100%;">
                <el-radio-button value="duration">按持续时间高压 (秒)</el-radio-button>
                <el-radio-button value="requests">按请求总量 (次)</el-radio-button>
              </el-radio-group>
            </el-form-item>

            <el-row :gutter="12">
              <el-col :span="12">
                <el-form-item label="并发线程数 (1~64)">
                  <el-input-number v-model="concurrency" :min="1" :max="64" style="width: 100%;" />
                </el-form-item>
              </el-col>
              <el-col :span="12">
                <el-form-item v-if="mode === 'duration'" label="持续高压时长 (2~60秒)">
                  <el-input-number v-model="durationSeconds" :min="2" :max="60" style="width: 100%;" />
                </el-form-item>
                <el-form-item v-else label="总请求数 (100~100000)">
                  <el-input-number v-model="totalRequests" :min="100" :max="100000" :step="1000" style="width: 100%;" />
                </el-form-item>
              </el-col>
            </el-row>

            <el-row :gutter="12">
              <el-col :span="12">
                <el-form-item label="调用方式">
                  <el-select v-model="callType" style="width: 100%;">
                    <el-option label="Sync 同步" value="sync" />
                    <el-option label="Future 异步" value="future" />
                    <el-option label="Callback 回调" value="callback" />
                  </el-select>
                </el-form-item>
              </el-col>
              <el-col :span="12">
                <el-form-item label="单次选路策略">
                  <el-select v-model="routing" style="width: 100%;">
                    <el-option label="★ 自适应反馈 (Adaptive)" value="adaptive" />
                    <el-option label="轮询 (RoundRobin)" value="round_robin" />
                    <el-option label="随机 (Random)" value="random" />
                    <el-option label="最少调用 (LeastUsed)" value="least_used" />
                  </el-select>
                </el-form-item>
              </el-col>
            </el-row>

            <el-form-item label="请求参数 (JSON，随方法自动更新)">
              <el-input v-model="paramsText" type="textarea" :rows="3" class="mono" spellcheck="false" />
            </el-form-item>

            <div class="action-stack">
              <el-button type="primary" :loading="statusData.running && !comparing" :disabled="comparing" @click="runSingleBenchmark">
                启动单策略高并发压测
              </el-button>
              <el-button type="success" :loading="comparing" :disabled="statusData.running && !comparing" @click="runCompareExperiment">
                {{ comparing ? compareStepLabel : '★ 一键运行四策略公平对照实验' }}
              </el-button>
              <el-button v-if="statusData.running" type="danger" plain @click="handleStopBenchmark">
                立即停止当前压测
              </el-button>
            </div>
          </el-form>
        </el-card>
      </el-col>

      <el-col :xs="24" :lg="15">
        <el-card shadow="never" class="card-panel" style="min-height: 550px;">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">压测实时指标、分位延迟与节点流量分布</span>
              <div style="display: flex; align-items: center; gap: 10px;">
                <el-switch v-model="useLogLatency" size="small" active-text="延迟对数坐标" />
                <el-tag v-if="statusData.running" type="warning">
                  进行中 · 已完成 {{ statusData.completed }} 次
                </el-tag>
                <el-tag v-else-if="lastReport" type="success">
                  {{ lastReport.routing }} · {{ lastReport.total_requests }} 次
                </el-tag>
              </div>
            </div>
          </template>

          <el-progress
            v-if="statusData.running"
            :percentage="Math.min(100, Math.round(statusData.progress || 0))"
            :stroke-width="14"
            striped
            striped-flow
            style="margin-bottom: 16px;"
          />

          <el-empty v-if="!lastReport && !activeTimeline.length" description="选择左侧高压场景并启动压测，将实时生成吞吐曲线、P99 分位与流量分布图" />

          <template v-if="lastReport">
            <div class="bench-kpi-row">
              <div class="bench-kpi">
                <div class="kpi-label">吞吐量 (QPS)</div>
                <div class="kpi-value" style="font-size: 21px; color: #2563eb;">{{ lastReport.qps.toFixed(1) }}</div>
              </div>
              <div class="bench-kpi">
                <div class="kpi-label">调用成功率</div>
                <div class="kpi-value" style="font-size: 21px; color: #059669;">{{ lastReport.success_rate.toFixed(2) }}%</div>
              </div>
              <div class="bench-kpi">
                <div class="kpi-label">平均延迟 (Avg)</div>
                <div class="kpi-value" style="font-size: 21px;">{{ lastReport.avg_ms.toFixed(2) }} ms</div>
              </div>
              <div class="bench-kpi">
                <div class="kpi-label">P99 尾部延迟</div>
                <div class="kpi-value" style="font-size: 21px; color: #dc2626;">{{ lastReport.p99_ms.toFixed(2) }} ms</div>
              </div>
            </div>

            <el-row :gutter="14" style="margin-bottom: 12px;">
              <el-col :xs="24" :md="13">
                <div class="subchart-title">请求延迟分位分布 (ms)</div>
                <EChartBox v-if="latencyChartOption" :option="latencyChartOption" height="215px" />
              </el-col>
              <el-col :xs="24" :md="11">
                <div class="subchart-title">各服务节点流量分担</div>
                <EChartBox v-if="distChartOption" :option="distChartOption" height="215px" />
              </el-col>
            </el-row>
          </template>

          <el-row v-if="liveQpsOption" :gutter="14" style="border-top: 1px dashed #e2e8f0; padding-top: 12px;">
            <el-col :xs="24" :md="12">
              <EChartBox :option="liveQpsOption" height="195px" />
            </el-col>
            <el-col :xs="24" :md="12">
              <EChartBox :option="liveLatencyOption" height="195px" />
            </el-col>
          </el-row>
        </el-card>
      </el-col>
    </el-row>

    <!-- 3. 科研论文白底三联图：四策略对照实验（解耦 QPS / 延迟 / 成功率，永不丢失） -->
    <el-card v-if="compareResults.length" shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">★ 多选路策略公平对照实验报表（科研论文白底三联图 · 切页自动保留）</span>
          <el-space>
            <el-tag type="success">每策略前已自动重置基线</el-tag>
            <el-button size="small" link type="danger" @click="compareResults = []; saveCompare()">清空本次对比</el-button>
          </el-space>
        </div>
      </template>
      <el-row :gutter="16">
        <el-col :xs="24" :lg="8">
          <EChartBox v-if="compareQpsOption" :option="compareQpsOption" height="270px" />
        </el-col>
        <el-col :xs="24" :lg="8">
          <EChartBox v-if="compareLatencyOption" :option="compareLatencyOption" height="270px" />
        </el-col>
        <el-col :xs="24" :lg="8">
          <EChartBox v-if="compareSuccessOption" :option="compareSuccessOption" height="270px" />
        </el-col>
      </el-row>
    </el-card>

    <!-- 4. 客户端五项调用反馈实时监控（创新点核心机制） -->
    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">★ 自适应选路核心：客户端本地「五项调用反馈」与限频探测状态机</span>
          <el-space>
            <el-tag size="small" type="info">每 1.5 秒实时同步</el-tag>
            <el-button size="small" plain @click="handleResetRouting">清空反馈窗口</el-button>
          </el-space>
        </div>
      </template>
      <el-table :data="feedbackRows" size="small" max-height="280" empty-text="发起 RPC 调用或压测后，此处实时显示各“方法+节点”的五项反馈指标">
        <el-table-column prop="method" label="服务方法" min-width="120" class-name="mono" />
        <el-table-column label="节点地址" width="145" class-name="mono">
          <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
        </el-table-column>
        <el-table-column label="① 平均延迟" width="105">
          <template #default="{ row }">{{ Number(row.avg_latency_ms).toFixed(2) }} ms</template>
        </el-table-column>
        <el-table-column label="② 近期失败率" width="105">
          <template #default="{ row }">{{ (Number(row.failure_rate) * 100).toFixed(1) }}%</template>
        </el-table-column>
        <el-table-column prop="consecutive_failures" label="③ 连续失败" width="90" />
        <el-table-column prop="inflight" label="④ 在途请求" width="90" />
        <el-table-column label="⑤ 最新反馈" width="125">
          <template #default="{ row }">{{ formatAgeMs(row.last_feedback_age_ms) }}</template>
        </el-table-column>
        <el-table-column label="探测恢复状态" min-width="155">
          <template #default="{ row }">
            <el-tag :type="stateLabel(row.state).type" size="small">{{ stateLabel(row.state).text }}</el-tag>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <!-- 5. 历史实验归档 -->
    <el-card shadow="never" class="card-panel">
      <template #header>
        <span class="card-title">历史压测实验归档（MySQL benchmark_experiments 表）</span>
      </template>
      <el-table :data="historyRecords" size="small" max-height="260" empty-text="暂无历史压测记录">
        <el-table-column prop="created_at" label="时间" width="175" class-name="mono" />
        <el-table-column prop="experiment_name" label="实验名称" min-width="140" />
        <el-table-column prop="method" label="方法" width="105" class-name="mono" />
        <el-table-column prop="routing" label="策略" width="100" />
        <el-table-column label="规模" width="115">
          <template #default="{ row }">{{ row.concurrency }}线程 × {{ row.total_requests }}</template>
        </el-table-column>
        <el-table-column label="QPS" width="90">
          <template #default="{ row }"><b>{{ Number(row.qps).toFixed(1) }}</b></template>
        </el-table-column>
        <el-table-column label="成功率" width="85">
          <template #default="{ row }">
            {{ Number(row.success_rate ?? (row.total_requests ? (row.succeeded * 100 / row.total_requests) : 0)).toFixed(2) }}%
          </template>
        </el-table-column>
        <el-table-column label="Avg / P99 (ms)" width="130">
          <template #default="{ row }">{{ Number(row.avg_ms).toFixed(2) }} / {{ Number(row.p99_ms).toFixed(2) }}</template>
        </el-table-column>
      </el-table>
    </el-card>
  </div>
</template>

<style scoped>
.fault-box {
  background: #f8fafc;
  border: 1px solid #e2e8f0;
  border-radius: 8px;
  padding: 10px 12px;
}
.fault-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 8px;
  font-size: 13px;
}
.action-stack {
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.action-stack :deep(.el-button + .el-button) {
  margin-left: 0;
}
.bench-kpi-row {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 10px;
  margin-bottom: 14px;
}
@media (max-width: 960px) {
  .bench-kpi-row {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
}
.bench-kpi {
  background: #f8fafc;
  border: 1px solid #e2e8f0;
  border-radius: 8px;
  padding: 10px 12px;
}
.subchart-title {
  font-size: 12.5px;
  font-weight: 600;
  color: #334155;
  margin-bottom: 4px;
}
</style>
