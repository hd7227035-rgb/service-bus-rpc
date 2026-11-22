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
})

onUnmounted(() => {
  clearInterval(timer)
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
  <div>
    <div class="page-header">
      <div>
        <h1 class="page-title">服务注册与发现治理</h1>
        <p class="page-subtitle">实时活连接集群、备用节点动态上下线扩缩容、30s/90s 心跳保活与持久化审计</p>
      </div>
      <div style="display: flex; align-items: center; gap: 10px; flex-wrap: wrap;">
        <el-input v-model="methodFilter" placeholder="搜索方法名 (如 add / calc_order)" clearable style="width: 230px;" />
        <el-button type="primary" :loading="loading" @click="refresh">刷新数据</el-button>
      </div>
    </div>

    <el-alert v-if="error" :title="`连接异常：${error}`" type="error" show-icon style="margin-bottom: 16px;" />

    <div class="kpi-grid">
      <div class="kpi-card">
        <div class="kpi-label">可发现服务方法</div>
        <div class="kpi-value">{{ groupedMethods.length }}</div>
        <div class="kpi-desc">去重后在线方法数量</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">在线节点 / 节点池</div>
        <div class="kpi-value">{{ uniqueNodesCount }} / {{ nodes.length || uniqueNodesCount }}</div>
        <div class="kpi-desc">含 {{ nodes.filter(x => !x.online && x.managed).length }} 个待命备用节点</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">心跳超时阈值</div>
        <div class="kpi-value">{{ healthTimeout }} s</div>
        <div class="kpi-desc">客户端每 30s 自动发送保活心跳</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">历史注册记录</div>
        <div class="kpi-value">{{ services.length }}</div>
        <div class="kpi-desc">{{ serviceSource === 'not_configured' ? '内存模式' : 'MySQL service_providers 表' }}</div>
      </div>
    </div>

    <!-- 节点池动态上下线控制台 -->
    <el-card v-if="nodes.length" shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">服务节点池动态扩缩容管理（界面一键上下线 · 与终端 scripts/node_ctl.sh 实时同步）</span>
          <el-tag size="small" type="info" class="mono">外部任意新节点连 :8081 注册后也会自动纳入</el-tag>
        </div>
      </template>
      <el-table :data="nodes" size="small" stripe>
        <el-table-column label="节点地址" width="150" class-name="mono">
          <template #default="{ row }"><b>{{ row.host }}:{{ row.port }}</b></template>
        </el-table-column>
        <el-table-column prop="label" label="节点角色" min-width="180" />
        <el-table-column label="状态" width="105">
          <template #default="{ row }">
            <el-tag :type="row.online ? 'success' : 'info'" size="small">
              {{ row.online ? '● 在线运行' : '○ 备用离线' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="承载方法数" width="105">
          <template #default="{ row }">{{ row.online ? `${row.method_count} 个` : '-' }}</template>
        </el-table-column>
        <el-table-column label="PID" width="85" class-name="mono">
          <template #default="{ row }">{{ row.pid || '-' }}</template>
        </el-table-column>
        <el-table-column label="动态操作" width="130">
          <template #default="{ row }">
            <el-button
              v-if="row.managed"
              size="small"
              :type="row.online ? 'danger' : 'primary'"
              plain
              :loading="nodeBusyPort === row.port"
              @click="toggleNode(row)"
            >
              {{ row.online ? '下线节点' : '上线节点' }}
            </el-button>
            <el-tag v-else size="small" type="warning">外部进程</el-tag>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">实时服务发现集群视图（按方法聚合）</span>
          <el-tag v-if="updated" type="info" size="small">每 3 秒自动同步 · {{ updated }}</el-tag>
        </div>
      </template>
      <el-table :data="groupedMethods" stripe empty-text="暂无在线可发现服务，请点击上方按钮上线服务节点">
        <el-table-column prop="method" label="服务方法名" width="190">
          <template #default="{ row }"><b class="mono">{{ row.method }}</b></template>
        </el-table-column>
        <el-table-column label="副本数" width="95">
          <template #default="{ row }">
            <el-tag type="primary" effect="light">{{ row.count }} 副本</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="在线提供者节点地址">
          <template #default="{ row }">
            <el-space wrap>
              <el-tag v-for="host in row.hosts" :key="host" type="success" effect="plain" class="mono">
                ● {{ host }}
              </el-tag>
            </el-space>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <div>
            <span class="card-title">心跳监测与节点健康度</span>
            <span style="font-size: 12px; color: #64748b; margin-left: 10px;">
              超过 {{ healthTimeout }} 秒无心跳将自动从上方“实时服务发现”剔除，此处仅留存断线/超时记录
            </span>
          </div>
          <el-radio-group v-model="healthFilter" size="small">
            <el-radio-button value="healthy">仅看健康在线 ({{ healthyCount }})</el-radio-button>
            <el-radio-button value="all">全部含断线记录 ({{ healthyCount + offlineHealthCount }})</el-radio-button>
          </el-radio-group>
        </div>
      </template>
      <el-table :data="filteredHealth" size="small" max-height="290" empty-text="暂无心跳检测记录">
        <el-table-column prop="method" label="服务方法" min-width="140" class-name="mono" />
        <el-table-column label="节点地址" width="155" class-name="mono">
          <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
        </el-table-column>
        <el-table-column label="最近心跳" width="100">
          <template #default="{ row }">
            {{ row.last_seen_ms < 1000 ? '刚刚' : `${Math.floor(row.last_seen_ms / 1000)} 秒前` }}
          </template>
        </el-table-column>
        <el-table-column label="保活余量" min-width="160">
          <template #default="{ row }">
            <div style="display: flex; align-items: center; gap: 8px;">
              <el-progress
                style="flex: 1;"
                :percentage="row.status === 'healthy' ? heartbeatPercent(row.last_seen_ms) : 0"
                :status="row.status === 'healthy' ? 'success' : 'exception'"
                :show-text="false"
                :stroke-width="8"
              />
              <span class="mono" style="font-size: 11px; color: #475569; min-width: 58px;">{{ ttlRemainingText(row) }}</span>
            </div>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="96">
          <template #default="{ row }">
            <el-tag :type="row.status === 'healthy' ? 'success' : row.status === 'timeout' ? 'warning' : 'danger'" size="small">
              {{ row.status === 'healthy' ? '健康在线' : row.status === 'timeout' ? '心跳超时' : '已断开' }}
            </el-tag>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <el-row :gutter="16">
      <el-col :xs="24" :lg="13">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">节点持久化注册历史</span>
              <el-radio-group v-model="statusFilter" size="small">
                <el-radio-button value="all">全部</el-radio-button>
                <el-radio-button value="online">在线</el-radio-button>
                <el-radio-button value="offline">离线</el-radio-button>
              </el-radio-group>
            </div>
          </template>
          <el-table :data="filteredHistory" size="small" max-height="300" empty-text="暂无持久化注册历史">
            <el-table-column prop="method" label="方法" min-width="130" class-name="mono" />
            <el-table-column prop="host" label="IP" width="115" class-name="mono" />
            <el-table-column prop="port" label="端口" width="72" class-name="mono" />
            <el-table-column label="记录状态" width="84">
              <template #default="{ row }">
                <el-tag :type="row.status === 'online' ? 'success' : 'info'" size="small">
                  {{ row.status === 'online' ? '在线' : '离线' }}
                </el-tag>
              </template>
            </el-table-column>
          </el-table>
        </el-card>
      </el-col>

      <el-col :xs="24" :lg="11">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">节点上下线事件时间轴</span>
              <el-tag size="small" type="info">{{ eventSource === 'not_configured' ? '内存' : 'MySQL' }}</el-tag>
            </div>
          </template>
          <div style="max-height: 300px; overflow-y: auto; padding: 4px 8px;">
            <el-empty v-if="!events.length" description="暂无上下线事件" :image-size="60" />
            <el-timeline v-else>
              <el-timeline-item
                v-for="ev in events.slice(0, 20)"
                :key="ev.id"
                :timestamp="ev.occurred_at"
                :type="ev.type === 'online' ? 'success' : 'danger'"
                placement="top"
              >
                <span class="mono"><b>{{ ev.method }}</b> @ {{ ev.host }}:{{ ev.port }}</span>
                <el-tag :type="ev.type === 'online' ? 'success' : 'danger'" size="small" style="margin-left: 8px;">
                  {{ ev.type === 'online' ? '上线' : '下线' }}
                </el-tag>
              </el-timeline-item>
            </el-timeline>
          </div>
        </el-card>
      </el-col>
    </el-row>
  </div>
</template>
