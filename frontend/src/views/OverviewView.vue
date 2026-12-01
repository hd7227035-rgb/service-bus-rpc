<script setup>
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { api } from '../api'
import TopologyCanvas from '../components/TopologyCanvas.vue'

const router = useRouter()
const loading = ref(false)
const nodeBusyPort = ref(null)
const error = ref('')
const updated = ref('')
const overview = ref({
  method_count: 0,
  node_count: 0,
  providers: [],
  nodes: [],
  consumers: [],
  storage: 'memory',
  topic_server: { online: false, topic_count: 0, connected_subscribers: 0 },
  topic_clients: [],
  events: [],
  benchmarks: []
})

let timer = null

const standbyCount = computed(() =>
  (overview.value.nodes || []).filter(n => !n.online && n.managed).length
)

async function refresh() {
  if (loading.value) return
  loading.value = true
  try {
    overview.value = await api.getOverview()
    updated.value = new Date().toLocaleTimeString()
    error.value = ''
  } catch (e) {
    error.value = e.message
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
      ElMessage.success(`节点 127.0.0.1:${node.port} 已优雅下线`)
    } else {
      await api.startNode(node.port)
      ElMessage.success(`节点 127.0.0.1:${node.port} 已动态上线并完成注册`)
    }
    await refresh()
  } catch (e) {
    ElMessage.error(e.message)
  } finally {
    nodeBusyPort.value = null
  }
}

async function resetConsumer(clientId) {
  try {
    await api.resetRouting(clientId)
    ElMessage.success(`已重置 ${clientId} 的自适应选路反馈窗口`)
    await refresh()
  } catch (e) {
    ElMessage.error(e.message)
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
</script>

<template>
  <div class="page-container">
    <header class="page-header">
      <div>
        <h1 class="page-title">系统总览</h1>
        <p class="page-subtitle">实时汇聚注册中心、多消费者 RPC 链路、服务节点运行指标与 Pub/Sub 主题总线的连通状态。</p>
      </div>
      <div class="page-actions">
        <span v-if="updated" class="sync-pill mono">同步 {{ updated }}</span>
        <el-button @click="router.push('/discovery')">节点健康治理</el-button>
        <el-button type="primary" :loading="loading" @click="refresh">刷新总览</el-button>
      </div>
    </header>

    <el-alert v-if="error" :title="`连接异常：${error}`" type="error" show-icon />

    <!-- 四格集成指标带 -->
    <section class="panel kpi-strip" aria-label="核心运行指标">
      <div class="kpi-cell">
        <span class="kpi-label">在线服务方法</span>
        <span class="kpi-value">{{ overview.method_count }}</span>
        <span class="kpi-meta">注册中心动态可发现方法总数</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">活跃 RPC 节点</span>
        <span class="kpi-value">
          {{ overview.node_count }}
          <span v-if="overview.nodes?.length" class="kpi-sub-num">/ {{ overview.nodes.length }}</span>
        </span>
        <span class="kpi-meta">
          {{ standbyCount > 0 ? `${standbyCount} 个备用扩容节点待命中 (:8087~:8090)` : '全部受控节点已接入或就绪' }}
        </span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">主题中心状态</span>
        <span
          class="kpi-value status-chip"
          :class="overview.topic_server?.online ? 'status-ok' : 'status-err'"
          style="font-size: 1.3125rem; margin-block: 0.125rem;"
        >
          <svg v-if="overview.topic_server?.online" width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z" clip-rule="evenodd" />
          </svg>
          <svg v-else width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zM8.28 7.22a.75.75 0 00-1.06 1.06L8.94 10l-1.72 1.72a.75.75 0 101.06 1.06L10 11.06l1.72 1.72a.75.75 0 101.06-1.06L11.06 10l1.72-1.72a.75.75 0 00-1.06-1.06L10 8.94 8.28 7.22z" clip-rule="evenodd" />
          </svg>
          <span>{{ overview.topic_server?.online ? '运行中' : '离线' }}</span>
        </span>
        <span class="kpi-meta tabular">
          {{ overview.topic_server?.online
            ? `${overview.topic_server.topic_count} 个主题 · ${overview.topic_clients?.length || 0} 客户端`
            : '请启动 topic_server (:18086)' }}
        </span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">持久化存储</span>
        <span class="kpi-value" style="font-size: 1.3125rem; margin-block: 0.125rem;">
          {{ overview.storage === 'mysql' ? 'MySQL' : '内存模式' }}
        </span>
        <span class="kpi-meta tabular">
          {{ overview.storage === 'mysql' ? '已接入 11 张核心表 · InnoDB' : '未配置 DB，仅进程内缓存' }}
        </span>
      </div>
    </section>

    <!-- 服务架构拓扑 -->
    <section class="panel" aria-labelledby="topo-heading">
      <div class="panel-header">
        <div>
          <h2 id="topo-heading" class="panel-title">服务架构拓扑与通信链路</h2>
          <p class="panel-sub">控制面与数据面分离展示 · 支持 2D 聚焦透视、3D 空间分层与框架通信原理视图切换</p>
        </div>
        <div class="page-actions">
          <el-button size="small" @click="router.push('/rpc')">RPC 调用调试</el-button>
          <el-button size="small" type="primary" plain @click="router.push('/benchmark')">进入高并发压测</el-button>
        </div>
      </div>
      <TopologyCanvas
        :nodes="overview.nodes || []"
        :consumers="overview.consumers || []"
        :topic-server="overview.topic_server"
        :topic-clients="overview.topic_clients || []"
        :busy-port="nodeBusyPort"
        @toggle-node="toggleNode"
        @navigate="(p) => router.push(p)"
        @reset-consumer="resetConsumer"
      />
    </section>

    <!-- 快捷动态扩缩容栏（含节点运行期 Collector 实时指标） -->
    <section v-if="overview.nodes?.length" class="panel" aria-labelledby="nodes-heading">
      <div class="panel-header">
        <div>
          <h2 id="nodes-heading" class="panel-title">集群动态扩缩容管理</h2>
          <p class="panel-sub">点击「上线」或「下线」可实时启停服务实例，并同步展示各节点 60s 运行期吞吐与 P99</p>
        </div>
        <span class="mono sync-pill">scripts/node_ctl.sh start 8087</span>
      </div>

      <div class="setting-list">
        <div v-for="n in overview.nodes" :key="n.port" class="setting-row">
          <div class="setting-row-main">
            <span
              class="setting-row-icon status-chip"
              :class="!n.online ? 'status-idle' : n.fault_mode === 'failing' ? 'status-err' : n.fault_mode === 'slow' ? 'status-warn' : 'status-ok'"
              :aria-label="n.online ? '在线' : '待命'"
            >
              {{ !n.online ? '○' : n.fault_mode === 'failing' ? '✕' : n.fault_mode === 'slow' ? '▲' : '●' }}
            </span>
            <div class="node-info-col">
              <div class="setting-row-title" :style="!n.online ? 'color: var(--text-secondary);' : undefined">
                <span>{{ n.label }}</span>
                <span class="mono tabular node-addr-text">127.0.0.1:{{ n.port }}</span>
                <span v-if="n.online && n.fault_mode === 'slow'" class="status-pill pill-warn tabular">
                  ▲ 慢节点 +{{ n.delay_ms }}ms
                </span>
                <span v-else-if="n.online && n.fault_mode === 'failing'" class="status-pill pill-err tabular">
                  ✕ 故障注入 {{ n.fail_rate }}%
                </span>
                <span v-else-if="!n.online" class="status-pill pill-idle">备用待命</span>
              </div>
              <div class="setting-row-desc tabular">
                {{ n.online
                  ? `已注册 ${n.method_count} 个方法${n.pid ? ` (PID ${n.pid})` : ''} · 60s 均吞吐 ${(n.qps_60s || 0).toFixed(1)} QPS · 均耗 ${(n.avg_ms || 0).toFixed(2)} ms · P99 ${(n.p99_ms || 0).toFixed(2)} ms`
                  : '未启动 · 点击右侧「上线」可随时拉起并自动向 RegisterServer 注册' }}
              </div>
            </div>
          </div>
          <div class="setting-row-actions">
            <el-button
              v-if="n.managed"
              size="small"
              :type="n.online ? 'danger' : 'primary'"
              :plain="n.online"
              :loading="nodeBusyPort === n.port"
              @click="toggleNode(n)"
            >
              {{ n.online ? '下线' : '上线' }}
            </el-button>
            <span v-else class="status-pill pill-warn">外部进程</span>
          </div>
        </div>
      </div>
    </section>

    <!-- 最近变更事件 & 最近压测记录 -->
    <div class="overview-grid">
      <section class="panel" aria-labelledby="recent-events-heading">
        <div class="panel-header">
          <h2 id="recent-events-heading" class="panel-title">最近节点上下线动态</h2>
          <el-button link type="primary" @click="router.push('/discovery')">全部记录</el-button>
        </div>
        <el-table :data="overview.events" size="small" max-height="255" empty-text="暂无节点变更事件">
          <el-table-column prop="occurred_at" label="时间" width="172" class-name="mono tabular" />
          <el-table-column prop="method" label="服务方法" min-width="110" show-overflow-tooltip />
          <el-table-column label="节点" width="136" class-name="mono tabular">
            <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
          </el-table-column>
          <el-table-column label="事件" width="88">
            <template #default="{ row }">
              <span class="status-pill" :class="row.type === 'online' ? 'pill-ok' : 'pill-err'">
                {{ row.type === 'online' ? '● 上线' : '✕ 下线' }}
              </span>
            </template>
          </el-table-column>
        </el-table>
      </section>

      <section class="panel" aria-labelledby="recent-bench-heading">
        <div class="panel-header">
          <h2 id="recent-bench-heading" class="panel-title">最近高并发压测实验</h2>
          <el-button link type="primary" @click="router.push('/benchmark')">去压测</el-button>
        </div>
        <el-table :data="overview.benchmarks" size="small" max-height="255" empty-text="暂未运行过压测实验">
          <el-table-column prop="method" label="方法" min-width="100" class-name="mono" show-overflow-tooltip />
          <el-table-column prop="routing" label="策略" width="106" />
          <el-table-column prop="concurrency" label="并发" width="60" class-name="tabular" />
          <el-table-column label="QPS" width="88" class-name="tabular">
            <template #default="{ row }">{{ Number(row.qps).toFixed(0) }}</template>
          </el-table-column>
          <el-table-column label="P99 (ms)" width="92" class-name="tabular">
            <template #default="{ row }">{{ Number(row.p99_ms).toFixed(2) }}</template>
          </el-table-column>
        </el-table>
      </section>
    </div>
  </div>
</template>

<style scoped>
.kpi-sub-num {
  font-size: 0.9375rem;
  font-weight: 400;
  color: var(--text-muted);
}

.node-info-col {
  min-inline-size: 0;
}

.node-addr-text {
  font-size: 0.84375rem;
  color: var(--text-secondary);
}

.overview-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 1.25rem;
}

@media (max-width: 1080px) {
  .overview-grid {
    grid-template-columns: 1fr;
  }
}
</style>
