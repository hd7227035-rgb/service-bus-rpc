<script setup>
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { api } from '../api'
import { buildParamsFromSchema, formatAgeMs } from '../utils/params'
import EChartBox from '../components/EChartBox.vue'

const COMPARE_STORAGE_KEY = 'service_bus_compare_results_v2'

const methods = ref([])
const consumers = ref([
  { id: 'bench-runner', label: '压测引擎调用端' },
  { id: 'gateway-console', label: '控制台调用端' },
  { id: 'order-consumer', label: '订单业务调用端' }
])
const faultNodes = ref([])
const feedbackRows = ref([])
const historyRecords = ref([])

const clientId = ref('bench-runner')
const method = ref('add')
const paramsText = ref('{\n  "a": 12,\n  "b": 30\n}')
const callType = ref('sync')
const routing = ref('adaptive')
const mode = ref('duration') // 'duration' | 'requests'
const concurrency = ref(32)
const totalRequests = ref(10000)
const durationSeconds = ref(10)
const useLogLatency = ref(false)
const feedbackConsumerFilter = ref('all')
const onlySampledFeedback = ref(false)

const statusData = ref({ running: false, completed: 0, total: 0, progress: 0, timeline: [], report: null })
const lastReport = ref(null)
const comparing = ref(false)
const compareStepLabel = ref('')
const compareResults = ref([])
const selectedCompareStrategy = ref('') // '' | 'round_robin' | 'random' | 'least_used' | 'adaptive' | '__latest__'

const qpsChartRef = ref(null)
const latChartRef = ref(null)
const succChartRef = ref(null)

let pollTimer = null
let fbTimer = null
let fbBusy = false
let isUnmounted = false

const selectedMeta = computed(() => methods.value.find(m => m.method === method.value))

// 右侧详图数据源：支持四策略对比完成后自由切换任意策略查看其独立 4 张图表 + KPI
const displayedReport = computed(() => {
  if (statusData.value?.running) {
    return lastReport.value
  }
  if (compareResults.value.length && selectedCompareStrategy.value && selectedCompareStrategy.value !== '__latest__') {
    const found = compareResults.value.find(r => r.routing === selectedCompareStrategy.value)
    if (found) return found
  }
  if (lastReport.value) return lastReport.value
  if (compareResults.value.length) return compareResults.value[compareResults.value.length - 1]
  return null
})

const hasDistinctLatestSingle = computed(() => {
  if (!lastReport.value || !compareResults.value.length) return false
  return !compareResults.value.some(
    r => r.routing === lastReport.value.routing &&
         r.total_requests === lastReport.value.total_requests &&
         Math.abs((r.qps || 0) - (lastReport.value.qps || 0)) < 0.01
  )
})

const filteredFeedbackRows = computed(() => {
  let list = feedbackConsumerFilter.value === 'all'
    ? feedbackRows.value
    : feedbackRows.value.filter(r => r.client_id === feedbackConsumerFilter.value)
  if (onlySampledFeedback.value) {
    list = list.filter(r => Number(r.last_feedback_age_ms) >= 0)
  }
  return [...list].sort((a, b) => {
    const ageA = Number(a.last_feedback_age_ms)
    const ageB = Number(b.last_feedback_age_ms)
    const hasA = ageA >= 0
    const hasB = ageB >= 0
    if (hasA !== hasB) return hasA ? -1 : 1
    if (hasA && ageA !== ageB) return ageA - ageB
    return 0
  })
})

watch(method, (val) => {
  if (val) paramsText.value = buildParamsFromSchema(val, methods.value)
})

function loadSavedCompare() {
  try {
    const raw = sessionStorage.getItem(COMPARE_STORAGE_KEY)
    if (raw) {
      const parsed = JSON.parse(raw)
      if (Array.isArray(parsed) && parsed.length) {
        compareResults.value = parsed
        selectedCompareStrategy.value = parsed[parsed.length - 1].routing || ''
      }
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
    const [m, f, h, fb, st, c] = await Promise.all([
      api.getMethods(),
      api.getFaultNodes(),
      api.getBenchmarkHistory(),
      api.getRoutingFeedback(),
      api.getBenchmarkStatus(),
      api.getConsumers().catch(() => ({ consumers: [] }))
    ])
    methods.value = m.methods || []
    if (methods.value.length) {
      if (!methods.value.find(x => x.method === method.value)) {
        method.value = methods.value[0].method
      }
      paramsText.value = buildParamsFromSchema(method.value, methods.value)
    }
    if (Array.isArray(c.consumers) && c.consumers.length) {
      consumers.value = c.consumers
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
  if (fbBusy || comparing.value || statusData.value?.running || isUnmounted) return
  fbBusy = true
  try {
    const fb = await api.getRoutingFeedback()
    feedbackRows.value = fb.feedback || []
  } catch {
    // 静默忽略轮询异常
  } finally {
    fbBusy = false
  }
}

onMounted(() => {
  isUnmounted = false
  loadSavedCompare()
  loadMeta()
  fbTimer = setInterval(refreshFeedback, 1500)
  window.addEventListener('servicebus:refresh', loadMeta)
})

onUnmounted(() => {
  isUnmounted = true
  clearTimeout(pollTimer)
  clearInterval(fbTimer)
  window.removeEventListener('servicebus:refresh', loadMeta)
})

async function setNodeMode(port, targetMode) {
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
    const target = feedbackConsumerFilter.value === 'all' ? '' : feedbackConsumerFilter.value
    await api.resetRouting(target)
    await refreshFeedback()
    ElMessage.success(target ? `已清空 ${target} 的选路反馈窗口` : '已清空全部服务调用端的本地选路反馈与计数基线')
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
    clearTimeout(pollTimer)
    pollTimer = null
    const tick = async () => {
      if (isUnmounted) {
        resolve(null)
        return
      }
      try {
        const st = await api.getBenchmarkStatus()
        statusData.value = st
        if (st.report) lastReport.value = st.report
        if (!st.running) {
          pollTimer = null
          resolve(st.report)
          return
        }
        pollTimer = setTimeout(tick, 250)
      } catch (e) {
        pollTimer = null
        reject(e)
      }
    }
    pollTimer = setTimeout(tick, 150)
  })
}

async function runSingleBenchmark() {
  let args
  try {
    args = JSON.parse(paramsText.value)
  } catch (e) {
    return ElMessage.error(`参数 JSON 格式错误: ${e.message}`)
  }
  selectedCompareStrategy.value = '__latest__'
  try {
    await api.startBenchmark({
      experiment_name: `${mode.value === 'duration' ? '持续高压' : '总量压测'}-${routing.value}`,
      clientId: clientId.value,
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
    if (report) {
      lastReport.value = report
      selectedCompareStrategy.value = '__latest__'
    }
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
        clientId: clientId.value,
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
        selectedCompareStrategy.value = s.key
        saveCompare()
      }
    }
    const [h, fb] = await Promise.all([api.getBenchmarkHistory(), api.getRoutingFeedback()])
    historyRecords.value = h.records || []
    feedbackRows.value = fb.feedback || []
    ElMessage.success('四策略公平对照实验全部完成，可在右侧面板点击策略按钮切换查看各自详细图表！')
  } catch (e) {
    ElMessage.error(`对照实验中断: ${e.message}`)
  } finally {
    comparing.value = false
    compareStepLabel.value = ''
  }
}

// 导出科研白底三联图高清 PNG
async function exportComparePng() {
  const urls = [
    qpsChartRef.value?.getDataURL(),
    latChartRef.value?.getDataURL(),
    succChartRef.value?.getDataURL()
  ].filter(Boolean)
  if (urls.length < 3) {
    return ElMessage.warning('请先等待三联图表渲染完成')
  }
  try {
    const imgs = await Promise.all(
      urls.map(src => new Promise((resolve, reject) => {
        const img = new Image()
        img.onload = () => resolve(img)
        img.onerror = reject
        img.src = src
      }))
    )
    const padX = 28
    const gap = 20
    const headerH = 56
    const w = imgs.reduce((s, im) => s + im.width, 0) + padX * 2 + gap * 2
    const h = Math.max(...imgs.map(im => im.height)) + headerH + 36
    const canvas = document.createElement('canvas')
    canvas.width = w
    canvas.height = h
    const ctx = canvas.getContext('2d')
    ctx.fillStyle = '#ffffff'
    ctx.fillRect(0, 0, w, h)

    ctx.fillStyle = '#1a1c1e'
    ctx.font = 'bold 26px -apple-system, "PingFang SC", "Microsoft YaHei", sans-serif'
    ctx.fillText(`ServiceBus RPC 四策略对照实验报表（方法: ${method.value} · 并发: ${concurrency.value}）`, padX, 38)

    let x = padX
    for (const im of imgs) {
      ctx.drawImage(im, x, headerH)
      x += im.width + gap
    }

    const link = document.createElement('a')
    link.download = `servicebus_compare_${method.value}_${Date.now()}.png`
    link.href = canvas.toDataURL('image/png')
    link.click()
    ElMessage.success('已导出高清科研白底三联图 (PNG)')
  } catch (e) {
    ElMessage.error(`导出图片失败: ${e.message}`)
  }
}

// 导出对照实验数据 CSV
function exportCompareCsv() {
  if (!compareResults.value.length) return
  const header = ['策略', 'RoutingKey', '方法', '并发', '总请求数', '成功数', '成功率(%)', 'QPS(req/s)', 'Min(ms)', 'Avg(ms)', 'P50(ms)', 'P90(ms)', 'P95(ms)', 'P99(ms)', 'Max(ms)']
  const rows = compareResults.value.map(r => [
    r.label || r.routing,
    r.routing,
    r.method,
    r.concurrency,
    r.total_requests,
    r.succeeded,
    Number(r.success_rate ?? 0).toFixed(2),
    Number(r.qps ?? 0).toFixed(2),
    Number(r.min_ms ?? 0).toFixed(2),
    Number(r.avg_ms ?? 0).toFixed(2),
    Number(r.p50_ms ?? 0).toFixed(2),
    Number(r.p90_ms ?? 0).toFixed(2),
    Number(r.p95_ms ?? 0).toFixed(2),
    Number(r.p99_ms ?? 0).toFixed(2),
    Number(r.max_ms ?? 0).toFixed(2)
  ])
  const csvContent = '\uFEFF' + [header, ...rows].map(line => line.map(v => `"${String(v).replace(/"/g, '""')}"`).join(',')).join('\n')
  const blob = new Blob([csvContent], { type: 'text/csv;charset=utf-8;' })
  const url = URL.createObjectURL(blob)
  const link = document.createElement('a')
  link.href = url
  link.download = `servicebus_compare_${method.value}_${Date.now()}.csv`
  link.click()
  URL.revokeObjectURL(url)
  ElMessage.success('已导出实验对比数据 (CSV)')
}

// 1. 实时 QPS & 延迟时序曲线（随当前查看策略动态联动）
const activeTimeline = computed(() => {
  if (statusData.value?.running && Array.isArray(statusData.value.timeline) && statusData.value.timeline.length) {
    return statusData.value.timeline
  }
  const rep = displayedReport.value
  if (Array.isArray(rep?.timeline) && rep.timeline.length) {
    return rep.timeline
  }
  return []
})

const liveQpsOption = computed(() => {
  const pts = activeTimeline.value
  if (!pts.length) return null
  return {
    backgroundColor: '#ffffff',
    tooltip: { trigger: 'axis' },
    legend: { top: 4, right: 12, data: ['实时吞吐量 (QPS)'], textStyle: { color: '#444746', fontSize: 12 } },
    grid: { left: 58, right: 20, top: 48, bottom: 32 },
    xAxis: {
      type: 'category',
      name: '时间(s)',
      nameLocation: 'middle',
      nameGap: 20,
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      data: pts.map(p => `${p.elapsed_s}s`),
      axisLabel: { color: '#5a5f66', fontSize: 11 },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: {
      type: 'value',
      name: 'QPS',
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      axisLabel: { color: '#5a5f66', fontSize: 11 },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    series: [
      {
        name: '实时吞吐量 (QPS)',
        type: 'line',
        smooth: 0.25,
        showSymbol: false,
        lineStyle: { width: 2.2, color: '#0b57d0' },
        areaStyle: { color: 'rgba(11, 87, 208, 0.08)' },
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
    legend: { top: 4, right: 12, data: ['瞬时平均延迟 (ms)'], textStyle: { color: '#444746', fontSize: 12 } },
    grid: { left: 54, right: 20, top: 48, bottom: 32 },
    xAxis: {
      type: 'category',
      name: '时间(s)',
      nameLocation: 'middle',
      nameGap: 20,
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      data: pts.map(p => `${p.elapsed_s}s`),
      axisLabel: { color: '#5a5f66', fontSize: 11 },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: {
      type: 'value',
      name: 'ms',
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      axisLabel: { color: '#5a5f66', fontSize: 11 },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    series: [
      {
        name: '瞬时平均延迟 (ms)',
        type: 'line',
        smooth: 0.25,
        showSymbol: false,
        lineStyle: { width: 2.2, color: '#b3261e' },
        areaStyle: { color: 'rgba(179, 38, 30, 0.07)' },
        data: pts.map(p => Number(p.avg_ms.toFixed(2)))
      }
    ]
  }
})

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

function shortStrategyName(key) {
  if (key === 'round_robin') return '轮询 (RR)'
  if (key === 'random') return '随机 (Random)'
  if (key === 'least_used') return '最少调用 (LU)'
  if (key === 'adaptive') return '自适应 (Adaptive)'
  return key
}

// 2. 当前查看策略：延迟分位柱状图
const latencyChartOption = computed(() => {
  const r = displayedReport.value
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
    grid: { left: 48, right: 16, top: 36, bottom: 28 },
    xAxis: {
      type: 'category',
      data: ['Min', 'Avg', 'P50', 'P90', 'P95', 'P99', 'Max'],
      axisLabel: { color: '#444746', fontSize: 11 },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: isLog
      ? {
          type: 'value',
          min: 0,
          max: maxLog,
          interval: 1,
          name: 'ms(log)',
          nameTextStyle: { color: '#5a5f66', fontSize: 11 },
          axisLabel: { formatter: formatLogAxisTick, color: '#5a5f66', fontSize: 11 },
          splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
        }
      : {
          type: 'value',
          name: 'ms',
          nameTextStyle: { color: '#5a5f66', fontSize: 11 },
          axisLabel: { color: '#5a5f66', fontSize: 11 },
          splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
        },
    series: [
      {
        type: 'bar',
        barMaxWidth: 32,
        label: {
          show: true,
          position: 'top',
          fontSize: 11,
          color: '#444746',
          formatter: (p) => String(p.data.raw)
        },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (p.dataIndex >= 5 ? '#b3261e' : p.dataIndex >= 3 ? '#c57600' : '#0b57d0')
        },
        data: plotData
      }
    ]
  }
})

// 3. 当前查看策略：节点流量分担横向条形图
const distChartOption = computed(() => {
  const dist = displayedReport.value?.distribution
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
      splitNumber: 2,
      axisLabel: { hideOverlap: true, formatter: formatCompactTick, fontSize: 11, color: '#5a5f66' },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    yAxis: {
      type: 'category',
      data: entries.map(e => e.portLabel),
      axisLabel: { color: '#1a1c1e', fontSize: 11 },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 22,
        itemStyle: { color: '#0b57d0', borderRadius: [0, 4, 4, 0] },
        label: {
          show: true,
          position: 'right',
          fontSize: 11,
          color: '#444746',
          formatter: (p) => `${formatCompactTick(p.value)} (${((p.value / grandTotal) * 100).toFixed(1)}%)`
        },
        data: entries.map(e => e.total)
      }
    ]
  }
})

// 4. 科研白底三联图
const compareQpsOption = computed(() => {
  if (!compareResults.value.length) return null
  return {
    backgroundColor: '#ffffff',
    title: { text: '① 系统吞吐量对比 (QPS，越高越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#1a1c1e' } },
    tooltip: { trigger: 'axis', formatter: (items) => `${items[0].name.replace('\n', ' ')}<br/>QPS: <b>${items[0].value} req/s</b>` },
    grid: { left: 52, right: 16, top: 58, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#444746' },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: {
      type: 'value',
      name: 'req/s',
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      splitNumber: 4,
      axisLabel: { formatter: formatCompactTick, color: '#5a5f66', fontSize: 11 },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 34,
        label: {
          show: true,
          position: 'top',
          fontSize: 11,
          fontWeight: 600,
          color: '#1a1c1e',
          formatter: (p) => (p.value >= 1000 ? `${(p.value / 1000).toFixed(1)}k` : String(p.value))
        },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (compareResults.value[p.dataIndex]?.routing === 'adaptive' ? '#0b57d0' : '#9aa4b2')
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
    title: { text: '② 平均与尾部延迟对比 (ms，越低越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#1a1c1e' } },
    tooltip: {
      trigger: 'axis',
      formatter: (items) => {
        const title = items[0].name.replace('\n', ' ')
        return [title, ...items.map(it => `${it.marker}${it.seriesName}: <b>${it.data.raw} ms</b>`)].join('<br/>')
      }
    },
    legend: { top: 30, data: ['Avg 延迟', 'P99 延迟'], textStyle: { fontSize: 11, color: '#444746' } },
    grid: { left: 50, right: 16, top: 76, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#444746' },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: isLog
      ? {
          type: 'value',
          min: 0,
          max: maxLog,
          interval: 1,
          name: 'ms(log)',
          nameTextStyle: { color: '#5a5f66', fontSize: 11 },
          axisLabel: { formatter: formatLogAxisTick, color: '#5a5f66', fontSize: 11 },
          splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
        }
      : {
          type: 'value',
          name: 'ms',
          nameTextStyle: { color: '#5a5f66', fontSize: 11 },
          splitNumber: 4,
          axisLabel: { color: '#5a5f66', fontSize: 11 },
          splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
        },
    series: [
      {
        name: 'Avg 延迟',
        type: 'bar',
        barMaxWidth: 20,
        barGap: '18%',
        label: { show: true, position: 'top', fontSize: 10, color: '#444746', formatter: (p) => String(p.data.raw) },
        itemStyle: { color: '#f29900', borderRadius: [4, 4, 0, 0] },
        data: avgData
      },
      {
        name: 'P99 延迟',
        type: 'bar',
        barMaxWidth: 20,
        label: { show: true, position: 'top', fontSize: 10, color: '#8c1d18', formatter: (p) => String(p.data.raw) },
        itemStyle: { color: '#b3261e', borderRadius: [4, 4, 0, 0] },
        data: p99Data
      }
    ]
  }
})

const compareSuccessOption = computed(() => {
  if (!compareResults.value.length) return null
  return {
    backgroundColor: '#ffffff',
    title: { text: '③ 调用成功率对比 (%，越高越好)', left: 'center', top: 6, textStyle: { fontSize: 13, fontWeight: 600, color: '#1a1c1e' } },
    tooltip: { trigger: 'axis', formatter: (items) => `${items[0].name.replace('\n', ' ')}<br/>成功率: <b>${items[0].value}%</b>` },
    grid: { left: 46, right: 16, top: 58, bottom: 52 },
    xAxis: {
      type: 'category',
      data: compareResults.value.map(wrapStrategyLabel),
      axisLabel: { interval: 0, fontSize: 11, lineHeight: 15, color: '#444746' },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    yAxis: {
      type: 'value',
      min: 0,
      max: 100,
      interval: 25,
      name: '%',
      nameTextStyle: { color: '#5a5f66', fontSize: 11 },
      axisLabel: { color: '#5a5f66', fontSize: 11 },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 34,
        label: { show: true, position: 'top', fontSize: 11, fontWeight: 600, formatter: '{c}%', color: '#1a1c1e' },
        itemStyle: {
          borderRadius: [4, 4, 0, 0],
          color: (p) => (compareResults.value[p.dataIndex]?.success_rate >= 99 ? '#137333' : '#9aa4b2')
        },
        data: compareResults.value.map(x => Number((x.success_rate ?? 0).toFixed(2)))
      }
    ]
  }
})

function stateLabel(state) {
  if (state === 'healthy') return { text: '● 健康 (Healthy)', shortText: '● 健康', pill: 'pill-ok' }
  if (state === 'pending_probe') return { text: '▲ 待探测 (PendingProbe)', shortText: '▲ 待探测', pill: 'pill-warn' }
  if (state === 'cooling_down') return { text: '✕ 冷却隔离 (CoolingDown)', shortText: '✕ 冷却隔离', pill: 'pill-err' }
  if (state === 'probing') return { text: '● 限量探测中 (Probing)', shortText: '● 探测中', pill: 'pill-accent' }
  return { text: state, shortText: state, pill: 'pill-idle' }
}
</script>

<template>
  <div class="page-container">
    <header class="page-header">
      <div>
        <h1 class="page-title">高并发与自适应选路</h1>
        <p class="page-subtitle">支持持续时间高压与总量吞吐双模式、四策略详图自由切换、EWMA 五项调用反馈及科研级图表导出。</p>
      </div>
      <div class="page-actions">
        <el-button @click="handleResetRouting">重置选路反馈基线</el-button>
        <el-button type="primary" plain @click="loadMeta">刷新节点与历史</el-button>
      </div>
    </header>

    <!-- 1. 实验环境：演示节点故障/延迟注入 -->
    <section class="panel" aria-labelledby="fault-heading">
      <div class="panel-header">
        <div>
          <h2 id="fault-heading" class="panel-title">对照实验环境控制：在线服务节点延迟与故障注入</h2>
          <p class="panel-sub">自动发现 8083..8099 在线节点；建议将其中 1 个副本（如 :8085）设为慢节点或高故障后，运行四策略对照实验</p>
        </div>
        <span class="sync-pill tabular">{{ faultNodes.length }} 个可注入节点</span>
      </div>
      <div class="panel-body">
        <el-empty v-if="!faultNodes.length" description="暂无可控制的在线演示节点" :image-size="48" />
        <div v-else class="fault-grid">
          <div
            v-for="node in faultNodes"
            :key="node.port"
            class="fault-box"
            :class="`fault-${node.mode}`"
          >
            <div class="fault-head">
              <strong class="mono tabular">127.0.0.1:{{ node.port }}</strong>
              <span
                class="status-pill tabular"
                :class="node.mode === 'normal' ? 'pill-ok' : node.mode === 'slow' ? 'pill-warn' : 'pill-err'"
              >
                {{ node.mode === 'normal' ? '● 正常' : node.mode === 'slow' ? `▲ +${node.delay_ms}ms` : `✕ ${node.fail_rate}% 故障` }}
              </span>
            </div>
            <el-button-group size="small" class="fault-btn-group">
              <el-button :type="node.mode === 'normal' ? 'success' : 'default'" @click="setNodeMode(node.port, 'normal')">正常</el-button>
              <el-button :type="node.mode === 'slow' ? 'warning' : 'default'" @click="setNodeMode(node.port, 'slow')">慢节点</el-button>
              <el-button :type="node.mode === 'failing' ? 'danger' : 'default'" @click="setNodeMode(node.port, 'failing')">高故障</el-button>
            </el-button-group>
          </div>
        </div>
      </div>
    </section>

    <!-- 2. 压测配置与分策略详图展示 -->
    <div class="bench-main-grid">
      <section class="panel" aria-labelledby="bench-cfg-heading">
        <div class="panel-header">
          <h2 id="bench-cfg-heading" class="panel-title">高并发压测参数配置</h2>
          <span class="status-pill pill-accent">双模式支持</span>
        </div>

        <div class="panel-body">
          <div class="preset-block">
            <div class="preset-label">快捷高压场景预设：</div>
            <div class="preset-btns">
              <el-button size="small" plain @click="applyPreset('sustained_high')">32线程×持续10秒</el-button>
              <el-button size="small" plain @click="applyPreset('extreme_req')">64线程×30000次</el-button>
              <el-button size="small" plain @click="applyPreset('normal_req')">16线程×5000次</el-button>
              <el-button size="small" plain @click="applyPreset('compare_fast')">4秒快速对照</el-button>
            </div>
          </div>

          <el-form label-position="top" @submit.prevent>
            <div class="form-two-col">
              <el-form-item label="压测服务调用端">
                <el-select v-model="clientId" style="width: 100%;">
                  <el-option v-for="c in consumers" :key="c.id" :label="c.label" :value="c.id" />
                </el-select>
              </el-form-item>
              <el-form-item label="目标服务方法">
                <el-select v-model="method" style="width: 100%;" filterable>
                  <el-option v-for="m in methods" :key="m.method" :label="m.method" :value="m.method" />
                </el-select>
              </el-form-item>
            </div>

            <div v-if="selectedMeta?.parameters?.length" class="schema-row">
              <span class="schema-label">参数契约:</span>
              <span v-for="p in selectedMeta.parameters" :key="p.name" class="schema-pill mono">
                {{ p.name }}: {{ p.type }}
              </span>
            </div>

            <el-form-item label="压测驱动模式">
              <el-radio-group v-model="mode" size="small" style="width: 100%;">
                <el-radio-button value="duration">按持续时间高压 (秒)</el-radio-button>
                <el-radio-button value="requests">按请求总量 (次)</el-radio-button>
              </el-radio-group>
            </el-form-item>

            <div class="form-two-col">
              <el-form-item label="并发线程数 (1~64)">
                <el-input-number v-model="concurrency" :min="1" :max="64" style="width: 100%;" />
              </el-form-item>
              <el-form-item v-if="mode === 'duration'" label="持续高压时长 (2~60秒)">
                <el-input-number v-model="durationSeconds" :min="2" :max="60" style="width: 100%;" />
              </el-form-item>
              <el-form-item v-else label="总请求数 (100~100000)">
                <el-input-number v-model="totalRequests" :min="100" :max="100000" :step="1000" style="width: 100%;" />
              </el-form-item>
            </div>

            <div class="form-two-col form-routing-col">
              <el-form-item label="调用方式">
                <el-select v-model="callType" style="width: 100%;">
                  <el-option label="Sync 同步" value="sync" />
                  <el-option label="Future 异步" value="future" />
                  <el-option label="Callback 回调" value="callback" />
                </el-select>
              </el-form-item>
              <el-form-item label="单次选路策略">
                <el-select v-model="routing" style="width: 100%;">
                  <el-option label="★ 自适应 (Adaptive)" value="adaptive" />
                  <el-option label="轮询 (RoundRobin)" value="round_robin" />
                  <el-option label="随机 (Random)" value="random" />
                  <el-option label="最少调用 (LeastUsed)" value="least_used" />
                </el-select>
              </el-form-item>
            </div>

            <el-form-item label="请求参数 (JSON，随方法自动更新)">
              <el-input v-model="paramsText" type="textarea" :rows="3" class="mono" spellcheck="false" />
            </el-form-item>

            <div class="action-stack">
              <el-button type="primary" :loading="statusData.running && !comparing" :disabled="comparing" @click="runSingleBenchmark">
                启动单策略高并发压测
              </el-button>
              <el-button type="success" plain :loading="comparing" :disabled="statusData.running && !comparing" @click="runCompareExperiment">
                {{ comparing ? compareStepLabel : '★ 一键运行四策略公平对照实验' }}
              </el-button>
              <el-button v-if="statusData.running" type="danger" plain @click="handleStopBenchmark">
                立即停止当前压测
              </el-button>
            </div>
          </el-form>
        </div>
      </section>

      <section class="panel bench-result-panel" aria-labelledby="bench-res-heading">
        <div class="panel-header">
          <h2 id="bench-res-heading" class="panel-title">压测实时指标、分位延迟与节点流量分布</h2>
          <div class="page-actions">
            <el-switch v-model="useLogLatency" size="small" active-text="延迟对数坐标" />
            <span v-if="statusData.running" class="status-pill pill-warn tabular">
              ▲ 进行中 · {{ statusData.completed }} 次
            </span>
            <span v-else-if="displayedReport" class="status-pill pill-ok tabular">
              ● {{ shortStrategyName(displayedReport.routing) }} · {{ displayedReport.total_requests }} 次
            </span>
          </div>
        </div>

        <div class="panel-body">
          <!-- 四策略对照详图切换栏（随时切回查看任意策略的 4 张图 + KPI） -->
          <div v-if="compareResults.length && !statusData.running" class="strategy-switch-bar">
            <span class="switch-label">切换查看策略详情：</span>
            <el-radio-group v-model="selectedCompareStrategy" size="small">
              <el-radio-button
                v-for="item in compareResults"
                :key="item.routing"
                :value="item.routing"
              >
                {{ shortStrategyName(item.routing) }}
              </el-radio-button>
              <el-radio-button v-if="hasDistinctLatestSingle" value="__latest__">
                最新单次
              </el-radio-button>
            </el-radio-group>
          </div>

          <el-progress
            v-if="statusData.running"
            :percentage="Math.min(100, Math.round(statusData.progress || 0))"
            :stroke-width="10"
            striped
            striped-flow
            style="margin-block-end: 1rem;"
          />

          <el-empty
            v-if="!displayedReport && !activeTimeline.length"
            description="选择左侧高压场景并启动压测，将实时生成吞吐曲线、P99 分位与流量分布图"
          />

          <template v-if="displayedReport">
            <!-- 四格集成指标带 -->
            <div class="bench-kpi-strip" aria-label="压测汇总指标">
              <div class="bench-kpi-cell">
                <span class="kpi-label">吞吐量 (QPS)</span>
                <span class="bench-kpi-val" style="color: var(--accent);">{{ displayedReport.qps.toFixed(1) }}</span>
              </div>
              <div class="bench-kpi-cell">
                <span class="kpi-label">调用成功率</span>
                <span class="bench-kpi-val" style="color: var(--status-ok);">{{ displayedReport.success_rate.toFixed(2) }}%</span>
              </div>
              <div class="bench-kpi-cell">
                <span class="kpi-label">平均延迟 (Avg)</span>
                <span class="bench-kpi-val">{{ displayedReport.avg_ms.toFixed(2) }} ms</span>
              </div>
              <div class="bench-kpi-cell">
                <span class="kpi-label">P99 尾部延迟</span>
                <span class="bench-kpi-val" style="color: var(--status-err);">{{ displayedReport.p99_ms.toFixed(2) }} ms</span>
              </div>
            </div>

            <div class="charts-two-col">
              <div>
                <div class="subchart-title">请求延迟分位分布 (ms)</div>
                <EChartBox v-if="latencyChartOption" :option="latencyChartOption" height="215px" />
              </div>
              <div>
                <div class="subchart-title">各服务节点流量分担</div>
                <EChartBox v-if="distChartOption" :option="distChartOption" height="215px" />
              </div>
            </div>
          </template>

          <div v-if="liveQpsOption" class="live-charts-row">
            <EChartBox :option="liveQpsOption" height="195px" />
            <EChartBox :option="liveLatencyOption" height="195px" />
          </div>
        </div>
      </section>
    </div>

    <!-- 3. 科研论文白底三联图：四策略对照实验 -->
    <section v-if="compareResults.length" class="panel" aria-labelledby="compare-heading">
      <div class="panel-header">
        <div>
          <h2 id="compare-heading" class="panel-title">多选路策略公平对照实验报表（科研白底三联图）</h2>
          <p class="panel-sub">解耦吞吐量、尾部延迟与调用成功率，支持一键导出 2x 高清科研图表 PNG 与实验 CSV 数据</p>
        </div>
        <div class="page-actions">
          <span class="status-pill pill-ok">● 每策略前已重置基线</span>
          <el-button size="small" plain @click="exportComparePng">导出高清图 (PNG)</el-button>
          <el-button size="small" plain @click="exportCompareCsv">导出数据 (CSV)</el-button>
          <el-button size="small" link type="danger" @click="compareResults = []; selectedCompareStrategy = ''; saveCompare()">清空</el-button>
        </div>
      </div>
      <div class="compare-charts-grid">
        <div class="compare-chart-cell">
          <EChartBox ref="qpsChartRef" v-if="compareQpsOption" :option="compareQpsOption" height="270px" />
        </div>
        <div class="compare-chart-cell">
          <EChartBox ref="latChartRef" v-if="compareLatencyOption" :option="compareLatencyOption" height="270px" />
        </div>
        <div class="compare-chart-cell">
          <EChartBox ref="succChartRef" v-if="compareSuccessOption" :option="compareSuccessOption" height="270px" />
        </div>
      </div>
    </section>

    <!-- 4. 客户端五项调用反馈实时监控 -->
    <section class="panel" aria-labelledby="feedback-heading">
      <div class="panel-header">
        <div>
          <h2 id="feedback-heading" class="panel-title">全策略节点健康体检与 EWMA 五项反馈窗口（Adaptive 选路核心依据）</h2>
          <p class="panel-sub">所有 RPC 选路策略每次调用均旁路采集「服务调用端 → 方法 + 服务提供端」的 EWMA 延迟（α=0.3）、近期失败率、连续失败次数与在途并发；按最新活跃反馈置顶</p>
        </div>
        <div class="page-actions">
          <el-radio-group v-model="feedbackConsumerFilter" size="small">
            <el-radio-button value="all">全部调用端</el-radio-button>
            <el-radio-button value="bench-runner">压测调用端</el-radio-button>
            <el-radio-button value="gateway-console">控制台调用端</el-radio-button>
            <el-radio-button value="order-consumer">订单调用端</el-radio-button>
          </el-radio-group>
          <el-checkbox v-model="onlySampledFeedback" size="small">仅看已有样本</el-checkbox>
          <span class="sync-pill">1.5s 同步</span>
          <el-button size="small" plain @click="handleResetRouting">清空反馈窗口</el-button>
        </div>
      </div>
      <el-table
        class="ewma-table"
        :data="filteredFeedbackRows"
        size="small"
        max-height="320"
        empty-text="发起 RPC 调用或压测后，此处实时按最新时间置顶显示各服务调用端对目标「方法 + 服务提供端」的五项体检指标"
      >
        <el-table-column prop="client_label" label="服务调用端" min-width="84" show-overflow-tooltip />
        <el-table-column prop="method" label="方法" min-width="56" class-name="mono" show-overflow-tooltip />
        <el-table-column label="服务提供端" width="106" class-name="mono tabular" show-overflow-tooltip>
          <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
        </el-table-column>
        <el-table-column label="① EWMA" width="78" class-name="tabular">
          <template #default="{ row }">{{ Number(row.avg_latency_ms).toFixed(2) }} ms</template>
        </el-table-column>
        <el-table-column label="② 失败率" width="72" class-name="tabular">
          <template #default="{ row }">{{ (Number(row.failure_rate) * 100).toFixed(1) }}%</template>
        </el-table-column>
        <el-table-column prop="consecutive_failures" label="③ 连续失败" width="80" class-name="tabular" />
        <el-table-column prop="inflight" label="④ 在途" width="64" class-name="tabular" />
        <el-table-column label="⑤ 反馈" width="68" class-name="tabular">
          <template #default="{ row }">{{ formatAgeMs(row.last_feedback_age_ms) }}</template>
        </el-table-column>
        <el-table-column label="探测恢复状态" min-width="96">
          <template #default="{ row }">
            <span class="status-pill" :class="stateLabel(row.state).pill" :title="stateLabel(row.state).text">
              {{ stateLabel(row.state).shortText }}
            </span>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 5. 历史实验归档 -->
    <section class="panel" aria-labelledby="bench-history-heading">
      <div class="panel-header">
        <h2 id="bench-history-heading" class="panel-title">历史压测实验归档</h2>
        <span class="sync-pill">MySQL benchmark_experiments 表</span>
      </div>
      <el-table class="bench-history-table" :data="historyRecords" size="small" max-height="260" empty-text="暂无历史压测记录">
        <el-table-column prop="created_at" label="时间" width="144" class-name="mono tabular" show-overflow-tooltip />
        <el-table-column prop="experiment_name" label="实验名称" min-width="92" show-overflow-tooltip />
        <el-table-column prop="method" label="方法" width="76" class-name="mono" show-overflow-tooltip />
        <el-table-column prop="routing" label="策略" width="84" />
        <el-table-column label="规模" width="94" class-name="tabular">
          <template #default="{ row }">{{ row.concurrency }}线程 × {{ row.total_requests }}</template>
        </el-table-column>
        <el-table-column label="QPS" width="72" class-name="tabular">
          <template #default="{ row }"><strong>{{ Number(row.qps).toFixed(1) }}</strong></template>
        </el-table-column>
        <el-table-column label="成功率" width="68" class-name="tabular">
          <template #default="{ row }">
            {{ Number(row.success_rate ?? (row.total_requests ? (row.succeeded * 100 / row.total_requests) : 0)).toFixed(2) }}%
          </template>
        </el-table-column>
        <el-table-column label="Avg / P99 (ms)" min-width="110" class-name="tabular">
          <template #default="{ row }">{{ Number(row.avg_ms).toFixed(2) }} / {{ Number(row.p99_ms).toFixed(2) }}</template>
        </el-table-column>
      </el-table>
    </section>
  </div>
</template>

<style scoped>
.fault-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(14rem, 1fr));
  gap: 0.75rem;
}

.fault-box {
  background: var(--bg-subtle);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  padding: 0.75rem;
  transition: border-color 0.14s ease, background-color 0.14s ease;
}

.fault-box.fault-slow {
  border-color: #fde293;
  background: #fffdf5;
}

.fault-box.fault-failing {
  border-color: #f6aea9;
  background: #fff9f9;
}

.fault-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 0.5rem;
  margin-block-end: 0.625rem;
  font-size: 0.875rem;
}

.fault-btn-group {
  width: 100%;
  display: flex;
}

.fault-btn-group :deep(.el-button) {
  flex: 1;
}

.bench-main-grid {
  display: grid;
  grid-template-columns: minmax(0, 9fr) minmax(0, 15fr);
  gap: 1.25rem;
  align-items: start;
}

.bench-result-panel {
  min-block-size: 36rem;
}

.strategy-switch-bar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.75rem;
  flex-wrap: wrap;
  padding: 0.5625rem 0.75rem;
  margin-block-end: 0.875rem;
  border: 1px solid #c2d7fa;
  background: #f4f8ff;
  border-radius: var(--radius-md);
}

.switch-label {
  font-size: 0.84375rem;
  font-weight: 600;
  color: var(--accent-ink);
}

.preset-block {
  margin-block-end: 0.875rem;
}

.preset-label {
  font-size: 0.8125rem;
  color: var(--text-muted);
  margin-block-end: 0.375rem;
}

.preset-btns {
  display: flex;
  flex-wrap: wrap;
  gap: 0.375rem;
}

.preset-btns :deep(.el-button + .el-button) {
  margin-left: 0;
}

.schema-row {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 0.375rem;
  margin-block-end: 0.875rem;
}

.schema-label {
  font-size: 0.8125rem;
  color: var(--text-muted);
}

.schema-pill {
  font-size: 0.8125rem;
  color: var(--text-secondary);
  background: var(--bg-subtle);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-sm);
  padding: 0.125rem 0.5rem;
}

.form-two-col {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 0.75rem;
}

.form-routing-col {
  grid-template-columns: minmax(0, 1fr) minmax(0, 1.35fr);
}

.action-stack {
  display: flex;
  flex-direction: column;
  gap: 0.5rem;
}

.action-stack :deep(.el-button + .el-button) {
  margin-left: 0;
}

.bench-kpi-strip {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  background: var(--bg-subtle);
  overflow: hidden;
  margin-block-end: 1rem;
}

.bench-kpi-cell {
  padding: 0.75rem 0.875rem;
  display: flex;
  flex-direction: column;
  gap: 0.125rem;
  min-inline-size: 0;
}

.bench-kpi-cell + .bench-kpi-cell {
  border-inline-start: 1px solid var(--border-hairline);
}

.bench-kpi-val {
  font-size: 1.3125rem;
  font-weight: 600;
  letter-spacing: -0.02em;
  line-height: 1.25;
  color: var(--text-primary);
  font-variant-numeric: tabular-nums;
}

.charts-two-col {
  display: grid;
  grid-template-columns: minmax(0, 13fr) minmax(0, 11fr);
  gap: 1rem;
  margin-block-end: 0.75rem;
}

.subchart-title {
  font-size: 0.84375rem;
  font-weight: 600;
  color: var(--text-secondary);
  margin-block-end: 0.25rem;
}

.live-charts-row {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 1rem;
  border-block-start: 1px solid var(--border-hairline);
  padding-block-start: 0.875rem;
}

.compare-charts-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
}

.compare-chart-cell {
  padding: 0.75rem 0.625rem;
  min-inline-size: 0;
}

.compare-chart-cell + .compare-chart-cell {
  border-inline-start: 1px solid var(--border-hairline);
}

.ewma-table :deep(.el-table__cell > .cell),
.bench-history-table :deep(.el-table__cell > .cell) {
  padding-inline: 0.25rem;
  font-size: 0.8125rem;
}

.ewma-table :deep(th.el-table__cell > .cell),
.bench-history-table :deep(th.el-table__cell > .cell) {
  font-size: 0.75rem;
  white-space: nowrap;
}

.ewma-table :deep(.mono.el-table__cell > .cell),
.bench-history-table :deep(.mono.el-table__cell > .cell) {
  font-size: 0.75rem;
}

.ewma-table :deep(.status-pill) {
  font-size: 0.75rem;
  padding: 0.125rem 0.4375rem;
  white-space: nowrap;
}

@media (max-width: 1120px) {
  .bench-main-grid,
  .compare-charts-grid {
    grid-template-columns: 1fr;
  }
  .compare-chart-cell + .compare-chart-cell {
    border-inline-start: none;
    border-block-start: 1px solid var(--border-hairline);
  }
}

@media (max-width: 820px) {
  .bench-kpi-strip {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
  .bench-kpi-cell:nth-child(3) {
    border-inline-start: none;
  }
  .bench-kpi-cell:nth-child(n + 3) {
    border-block-start: 1px solid var(--border-hairline);
  }
  .charts-two-col,
  .live-charts-row,
  .form-two-col {
    grid-template-columns: 1fr;
  }
}
</style>
