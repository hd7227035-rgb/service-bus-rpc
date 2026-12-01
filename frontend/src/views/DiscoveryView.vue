<script setup>
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { api } from '../api'

const loading = ref(false)
const nodeBusyPort = ref(null)
const error = ref('')
const updated = ref('')
const methodFilter = ref('')
const statusFilter = ref('all')
const healthFilter = ref('healthy')

const live = ref([])
const nodes = ref([])
const health = ref([])
const healthTimeout = ref(90)
const services = ref([])
const serviceSource = ref('not_configured')
const events = ref([])
const eventSource = ref('not_configured')

let timer = null

async function refresh() {
  if (loading.value) return
  loading.value = true
  try {
    const [d, n, h, s, e] = await Promise.all([
      api.getDiscovery(),
      api.getNodes(),
      api.getHealth(),
      api.getServices(),
      api.getEvents()
    ])
    live.value = d.providers || []
    nodes.value = n.nodes || []
    health.value = h.providers || []
    healthTimeout.value = h.timeout_seconds ?? 90
    services.value = s.services || []
    serviceSource.value = s.source || 'not_configured'
    events.value = e.events || []
    eventSource.value = e.source || 'not_configured'
    updated.value = new Date().toLocaleTimeString()
    error.value = ''
  } catch (err) {
    error.value = err.message
  } finally {
    loading.value = false
  }
}

async function toggleNode(node) {
  if (!node.managed || nodeBusyPort.value) return
  nodeBusyPort.value = node.port
  try {
    if (node.online) {
      await api.stopNode(node.port)
      ElMessage.success(`节点 :${node.port} 已下线`)
    } else {
      await api.startNode(node.port)
      ElMessage.success(`节点 :${node.port} 已上线`)
    }
    await refresh()
  } catch (e) {
    ElMessage.error(e.message)
  } finally {
    nodeBusyPort.value = null
  }
}

onMounted(() => {
  refresh()
  timer = setInterval(refresh, 3000)
  window.addEventListener('servicebus:refresh', refresh)
})

onUnmounted(() => {
  clearInterval(timer)
  window.removeEventListener('servicebus:refresh', refresh)
})

const groupedMethods = computed(() => {
  const map = new Map()
  for (const row of live.value) {
    if (methodFilter.value && !row.method.toLowerCase().includes(methodFilter.value.toLowerCase())) {
      continue
    }
    if (!map.has(row.method)) map.set(row.method, [])
    map.get(row.method).push(`${row.host}:${row.port}`)
  }
  return Array.from(map.entries()).map(([method, hosts]) => ({
    method,
    hosts: hosts.sort(),
    count: hosts.length
  }))
})

const uniqueNodesCount = computed(() => new Set(live.value.map(r => `${r.host}:${r.port}`)).size)

const filteredHealth = computed(() => {
  return health.value.filter(r => {
    const matchMethod = !methodFilter.value || r.method.toLowerCase().includes(methodFilter.value.toLowerCase())
    const matchHealth = healthFilter.value === 'all' || r.status === 'healthy'
    return matchMethod && matchHealth
  })
})
const healthyCount = computed(() => health.value.filter(r => r.status === 'healthy').length)
const offlineHealthCount = computed(() => health.value.filter(r => r.status !== 'healthy').length)

const filteredHistory = computed(() => {
  return services.value.filter(r => {
    const matchMethod = !methodFilter.value || r.method.toLowerCase().includes(methodFilter.value.toLowerCase())
    const matchStatus = statusFilter.value === 'all' || r.status === statusFilter.value
    return matchMethod && matchStatus
  })
})

function heartbeatPercent(lastSeenMs) {
  return Math.round(Math.max(0, 100 - (lastSeenMs / (healthTimeout.value * 1000)) * 100))
}

function ttlRemainingText(row) {
  if (row.status !== 'healthy') return '已过期'
  const rem = Math.max(0, Math.round(healthTimeout.value - row.last_seen_ms / 1000))
  return `剩余 ${rem}s`
}
</script>

<template>
  <div class="page-container">
    <header class="page-header">
      <div>
        <h1 class="page-title">服务注册与发现</h1>
        <p class="page-subtitle">实时活连接集群、备用节点动态扩缩容、30s/90s 心跳保活监测与持久化审计。</p>
      </div>
      <div class="page-actions">
        <el-input
          v-model="methodFilter"
          placeholder="搜索服务方法名..."
          clearable
          style="width: 15rem;"
        />
        <el-button type="primary" :loading="loading" @click="refresh">刷新数据</el-button>
      </div>
    </header>

    <el-alert v-if="error" :title="`连接异常：${error}`" type="error" show-icon />

    <!-- 四格集成指标带 -->
    <section class="panel kpi-strip" aria-label="注册发现核心指标">
      <div class="kpi-cell">
        <span class="kpi-label">可发现服务方法</span>
        <span class="kpi-value">{{ groupedMethods.length }}</span>
        <span class="kpi-meta">去重后在线方法数量</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">在线节点 / 节点池</span>
        <span class="kpi-value">{{ uniqueNodesCount }} / {{ nodes.length || uniqueNodesCount }}</span>
        <span class="kpi-meta tabular">含 {{ nodes.filter(x => !x.online && x.managed).length }} 个待命备用节点</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">心跳超时阈值</span>
        <span class="kpi-value">{{ healthTimeout }} s</span>
        <span class="kpi-meta">客户端每 30s 自动发送保活心跳</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">历史注册记录</span>
        <span class="kpi-value">{{ services.length }}</span>
        <span class="kpi-meta">{{ serviceSource === 'not_configured' ? '内存模式' : 'MySQL service_providers 表' }}</span>
      </div>
    </section>

    <!-- 节点池动态上下线控制台（融合运行期 QPS/Avg/P99 与慢节点/故障状态） -->
    <section v-if="nodes.length" class="panel" aria-labelledby="pool-heading">
      <div class="panel-header">
        <div>
          <h2 id="pool-heading" class="panel-title">服务节点池动态扩缩容管理</h2>
          <p class="panel-sub">界面一键启停服务提供端 · 实时聚合慢节点/故障注入状态、60s 吞吐、Avg / P99 与终端 scripts/node_ctl.sh 同步</p>
        </div>
        <span class="mono sync-pill">共 {{ nodes.length }} 台 · 外部节点连 :8081 自动纳入</span>
      </div>
      <el-table class="node-pool-table" :data="nodes" size="small" max-height="310" stripe>
        <el-table-column label="节点地址" width="130" class-name="mono tabular">
          <template #default="{ row }"><strong>{{ row.host }}:{{ row.port }}</strong></template>
        </el-table-column>
        <el-table-column prop="label" label="节点角色" min-width="146" show-overflow-tooltip />
        <el-table-column label="运行与故障状态" width="132">
          <template #default="{ row }">
            <span
              class="status-pill tabular"
              :class="!row.online ? 'pill-idle' : row.fault_mode === 'failing' ? 'pill-err' : row.fault_mode === 'slow' ? 'pill-warn' : 'pill-ok'"
            >
              {{ !row.online
                ? '○ 备用离线'
                : row.fault_mode === 'failing'
                  ? `✕ 故障 ${row.fail_rate}%`
                  : row.fault_mode === 'slow'
                    ? `▲ 慢 +${row.delay_ms}ms`
                    : '● 在线正常' }}
            </span>
          </template>
        </el-table-column>
        <el-table-column label="方法" width="56" class-name="tabular">
          <template #default="{ row }">{{ row.online ? `${row.method_count} 个` : '-' }}</template>
        </el-table-column>
        <el-table-column label="60s QPS · Avg / P99" min-width="156" class-name="tabular">
          <template #default="{ row }">
            {{ row.online
              ? `${(row.qps_60s || 0).toFixed(1)} · ${(row.avg_ms || 0).toFixed(2)} / ${(row.p99_ms || 0).toFixed(2)}ms`
              : '-' }}
          </template>
        </el-table-column>
        <el-table-column label="PID" width="62" class-name="mono tabular">
          <template #default="{ row }">{{ row.pid || '-' }}</template>
        </el-table-column>
        <el-table-column label="动态操作" width="84">
          <template #default="{ row }">
            <el-button
              v-if="row.managed"
              size="small"
              :type="row.online ? 'danger' : 'primary'"
              :plain="row.online"
              :loading="nodeBusyPort === row.port"
              @click="toggleNode(row)"
            >
              {{ row.online ? '下线' : '上线' }}
            </el-button>
            <span v-else class="status-pill pill-warn">外部</span>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 实时服务发现集群视图 -->
    <section class="panel" aria-labelledby="discovery-heading">
      <div class="panel-header">
        <div>
          <h2 id="discovery-heading" class="panel-title">实时服务发现集群视图（按方法聚合）</h2>
          <p class="panel-sub">展示当前注册中心内存路由表中的可用服务契约与实例副本</p>
        </div>
        <div class="page-actions">
          <span class="status-pill pill-accent tabular">共 {{ groupedMethods.length }} 个方法</span>
          <span v-if="updated" class="sync-pill mono">每 3 秒自动同步 · {{ updated }}</span>
        </div>
      </div>
      <el-table :data="groupedMethods" max-height="310" stripe empty-text="暂无在线可发现服务，请点击上方按钮上线服务提供端">
        <el-table-column prop="method" label="服务方法名" width="210">
          <template #default="{ row }">
            <span class="mono method-name">{{ row.method }}</span>
          </template>
        </el-table-column>
        <el-table-column label="副本数" width="105">
          <template #default="{ row }">
            <span class="status-pill pill-accent tabular">{{ row.count }} 副本</span>
          </template>
        </el-table-column>
        <el-table-column label="在线服务提供端节点地址" min-width="260">
          <template #default="{ row }">
            <div class="provider-list">
              <span v-for="host in row.hosts" :key="host" class="status-pill pill-ok mono tabular">
                ● {{ host }}
              </span>
            </div>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 心跳监测与节点健康度 -->
    <section class="panel" aria-labelledby="health-heading">
      <div class="panel-header">
        <div>
          <h2 id="health-heading" class="panel-title">心跳监测与节点健康度</h2>
          <p class="panel-sub">超过 {{ healthTimeout }} 秒无心跳将自动从上方「实时服务发现」剔除，此处留存断线/超时记录</p>
        </div>
        <el-radio-group v-model="healthFilter" size="small">
          <el-radio-button value="healthy">仅看健康在线 ({{ healthyCount }})</el-radio-button>
          <el-radio-button value="all">全部含断线记录 ({{ healthyCount + offlineHealthCount }})</el-radio-button>
        </el-radio-group>
      </div>
      <el-table :data="filteredHealth" size="small" max-height="290" empty-text="暂无心跳检测记录">
        <el-table-column prop="method" label="服务方法" min-width="140" class-name="mono" />
        <el-table-column label="节点地址" width="155" class-name="mono tabular">
          <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
        </el-table-column>
        <el-table-column label="最近心跳" width="105" class-name="tabular">
          <template #default="{ row }">
            {{ row.last_seen_ms < 1000 ? '刚刚' : `${Math.floor(row.last_seen_ms / 1000)} 秒前` }}
          </template>
        </el-table-column>
        <el-table-column label="保活余量" min-width="175">
          <template #default="{ row }">
            <div class="ttl-cell">
              <el-progress
                style="flex: 1;"
                :percentage="row.status === 'healthy' ? heartbeatPercent(row.last_seen_ms) : 0"
                :color="row.status === 'healthy' ? '#137333' : '#b3261e'"
                :show-text="false"
                :stroke-width="7"
              />
              <span class="mono tabular ttl-text">{{ ttlRemainingText(row) }}</span>
            </div>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="110">
          <template #default="{ row }">
            <span
              class="status-pill"
              :class="row.status === 'healthy' ? 'pill-ok' : row.status === 'timeout' ? 'pill-warn' : 'pill-err'"
            >
              {{ row.status === 'healthy' ? '● 健康在线' : row.status === 'timeout' ? '▲ 心跳超时' : '✕ 已断开' }}
            </span>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 持久化注册历史与事件时间轴 -->
    <div class="discovery-bottom-grid">
      <section class="panel" aria-labelledby="history-heading">
        <div class="panel-header">
          <h2 id="history-heading" class="panel-title">节点持久化注册历史</h2>
          <el-radio-group v-model="statusFilter" size="small">
            <el-radio-button value="all">全部</el-radio-button>
            <el-radio-button value="online">在线</el-radio-button>
            <el-radio-button value="offline">离线</el-radio-button>
          </el-radio-group>
        </div>
        <el-table :data="filteredHistory" size="small" max-height="300" empty-text="暂无持久化注册历史">
          <el-table-column prop="method" label="方法" min-width="130" class-name="mono" />
          <el-table-column prop="host" label="IP" width="115" class-name="mono tabular" />
          <el-table-column prop="port" label="端口" width="72" class-name="mono tabular" />
          <el-table-column label="记录状态" width="90">
            <template #default="{ row }">
              <span class="status-pill" :class="row.status === 'online' ? 'pill-ok' : 'pill-idle'">
                {{ row.status === 'online' ? '● 在线' : '○ 离线' }}
              </span>
            </template>
          </el-table-column>
        </el-table>
      </section>

      <section class="panel" aria-labelledby="timeline-heading">
        <div class="panel-header">
          <h2 id="timeline-heading" class="panel-title">节点上下线事件时间轴</h2>
          <span class="sync-pill">{{ eventSource === 'not_configured' ? '内存' : 'MySQL' }}</span>
        </div>
        <div class="panel-body timeline-wrap">
          <el-empty v-if="!events.length" description="暂无上下线事件" :image-size="60" />
          <el-timeline v-else>
            <el-timeline-item
              v-for="ev in events.slice(0, 20)"
              :key="ev.id"
              :timestamp="ev.occurred_at"
              :color="ev.type === 'online' ? '#137333' : '#b3261e'"
              placement="top"
            >
              <div class="timeline-row">
                <span class="mono tabular"><strong>{{ ev.method }}</strong> @ {{ ev.host }}:{{ ev.port }}</span>
                <span class="status-pill" :class="ev.type === 'online' ? 'pill-ok' : 'pill-err'">
                  {{ ev.type === 'online' ? '● 上线' : '✕ 下线' }}
                </span>
              </div>
            </el-timeline-item>
          </el-timeline>
        </div>
      </section>
    </div>
  </div>
</template>

<style scoped>
.method-name {
  font-weight: 600;
  color: var(--text-primary);
}

.node-pool-table :deep(.el-table__cell > .cell) {
  padding-inline: 0.3125rem;
  font-size: 0.8125rem;
}

.node-pool-table :deep(th.el-table__cell > .cell) {
  font-size: 0.75rem;
  white-space: nowrap;
}

.node-pool-table :deep(.status-pill) {
  white-space: nowrap;
  font-size: 0.75rem;
  padding: 0.125rem 0.4375rem;
}

.provider-list {
  display: flex;
  flex-wrap: wrap;
  gap: 0.375rem;
}

.ttl-cell {
  display: flex;
  align-items: center;
  gap: 0.5rem;
}

.ttl-text {
  font-size: 0.8125rem;
  color: var(--text-secondary);
  min-inline-size: 4rem;
}

.discovery-bottom-grid {
  display: grid;
  grid-template-columns: 1.25fr 1fr;
  gap: 1.25rem;
}

.timeline-wrap {
  max-block-size: 18.75rem;
  overflow-y: auto;
}

.timeline-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.5rem;
  flex-wrap: wrap;
  font-size: 0.875rem;
}

@media (max-width: 1080px) {
  .discovery-bottom-grid {
    grid-template-columns: 1fr;
  }
}
</style>
