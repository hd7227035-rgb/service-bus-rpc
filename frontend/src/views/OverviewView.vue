<script setup>
import { onMounted, onUnmounted, ref } from 'vue'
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
  storage: 'memory',
  topic_server: { online: false, topic_count: 0, connected_subscribers: 0 },
  topic_clients: [],
  events: [],
  benchmarks: []
})

let timer = null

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

onMounted(() => {
  refresh()
  timer = setInterval(refresh, 3000)
})

onUnmounted(() => {
  clearInterval(timer)
})
</script>

<template>
  <div>
    <div class="page-header">
      <div>
        <h1 class="page-title">系统总览与分布式架构拓扑</h1>
        <p class="page-subtitle">实时汇聚注册中心、多副本 RPC 集群、主题中心与高并发压测状态，支持 2D / 3D 视图一键切换</p>
      </div>
      <div style="display: flex; align-items: center; gap: 10px;">
        <el-tag v-if="updated" type="info" effect="plain">最近同步 {{ updated }}</el-tag>
        <el-button type="primary" :loading="loading" @click="refresh">刷新总览</el-button>
      </div>
    </div>

    <el-alert v-if="error" :title="`连接异常：${error}`" type="error" show-icon style="margin-bottom: 16px;" />

    <div class="kpi-grid">
      <div class="kpi-card">
        <div class="kpi-label">在线服务方法</div>
        <div class="kpi-value">{{ overview.method_count }}</div>
        <div class="kpi-desc">注册中心动态可发现方法总数</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">活跃 RPC 节点</div>
        <div class="kpi-value">{{ overview.node_count }}</div>
        <div class="kpi-desc">支持动态扩容备用节点 (:8087~:8090)</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">主题服务状态</div>
        <div class="kpi-value" :style="{ color: overview.topic_server?.online ? '#10b981' : '#ef4444' }">
          {{ overview.topic_server?.online ? '在线' : '离线' }}
        </div>
        <div class="kpi-desc">
          {{ overview.topic_server?.online
            ? `${overview.topic_server.topic_count} 个主题 · ${overview.topic_clients?.length || 0} 客户端`
            : '请启动 topic_server (:18086)' }}
        </div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">数据持久化引擎</div>
        <div class="kpi-value" style="font-size: 20px; padding-top: 4px;">
          {{ overview.storage === 'mysql' ? 'MySQL 数据库' : '内存模式' }}
        </div>
        <div class="kpi-desc">
          {{ overview.storage === 'mysql' ? '已接入 11 张业务与实验表' : '未配置 DB，仅进程内缓存' }}
        </div>
      </div>
    </div>

    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">ServiceBus 分布式微服务实时架构拓扑</span>
          <el-space>
            <el-button size="small" @click="router.push('/discovery')">节点健康治理</el-button>
            <el-button size="small" type="primary" plain @click="router.push('/benchmark')">进入高并发压测</el-button>
          </el-space>
        </div>
      </template>
      <TopologyCanvas
        :nodes="overview.nodes || []"
        :topic-server="overview.topic_server"
        :topic-clients="overview.topic_clients || []"
      />
    </el-card>

    <!-- 快捷动态扩缩容栏 -->
    <el-card v-if="overview.nodes?.length" shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">集群动态扩缩容快捷演示（点击按钮即可实时上线备用节点或下线运行节点，同步驱动上方拓扑变化）</span>
          <el-tag size="small" type="info" class="mono">终端同步指令: bash scripts/node_ctl.sh start 8087</el-tag>
        </div>
      </template>
      <div class="node-quick-grid">
        <div v-for="n in overview.nodes" :key="n.port" class="node-quick-item" :class="{ online: n.online }">
          <div class="node-quick-top">
            <span class="mono" style="font-weight: 700;">:{{ n.port }}</span>
            <el-tag size="small" :type="n.online ? 'success' : 'info'">
              {{ n.online ? '在线' : '备用/离线' }}
            </el-tag>
          </div>
          <div class="node-quick-label">{{ n.label }}</div>
          <div class="node-quick-foot">
            <span style="font-size: 11px; color: #64748b;">{{ n.online ? `${n.method_count} 方法` : '未启动' }}</span>
            <el-button
              v-if="n.managed"
              size="small"
              :type="n.online ? 'danger' : 'primary'"
              plain
              :loading="nodeBusyPort === n.port"
              @click="toggleNode(n)"
            >
              {{ n.online ? '下线' : '上线' }}
            </el-button>
            <el-tag v-else size="small" type="warning">外部进程</el-tag>
          </div>
        </div>
      </div>
    </el-card>

    <el-row :gutter="16">
      <el-col :xs="24" :lg="12">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">最近节点上下线动态</span>
              <el-button link type="primary" @click="router.push('/discovery')">全部记录</el-button>
            </div>
          </template>
          <el-table :data="overview.events" size="small" max-height="250" empty-text="暂无节点变更事件">
            <el-table-column prop="occurred_at" label="时间" width="175" class-name="mono" />
            <el-table-column prop="method" label="服务方法" min-width="110" />
            <el-table-column label="节点" width="135" class-name="mono">
              <template #default="{ row }">{{ row.host }}:{{ row.port }}</template>
            </el-table-column>
            <el-table-column label="事件" width="76">
              <template #default="{ row }">
                <el-tag :type="row.type === 'online' ? 'success' : 'danger'" size="small">
                  {{ row.type === 'online' ? '上线' : '下线' }}
                </el-tag>
              </template>
            </el-table-column>
          </el-table>
        </el-card>
      </el-col>

      <el-col :xs="24" :lg="12">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">最近高并发压测实验</span>
              <el-button link type="primary" @click="router.push('/benchmark')">去压测</el-button>
            </div>
          </template>
          <el-table :data="overview.benchmarks" size="small" max-height="250" empty-text="暂未运行过压测实验">
            <el-table-column prop="method" label="方法" min-width="100" />
            <el-table-column prop="routing" label="策略" width="100" />
            <el-table-column prop="concurrency" label="并发" width="56" />
            <el-table-column label="QPS" width="88">
              <template #default="{ row }">{{ Number(row.qps).toFixed(0) }}</template>
            </el-table-column>
            <el-table-column label="P99 (ms)" width="88">
              <template #default="{ row }">{{ Number(row.p99_ms).toFixed(2) }}</template>
            </el-table-column>
          </el-table>
        </el-card>
      </el-col>
    </el-row>
  </div>
</template>

<style scoped>
.node-quick-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(190px, 1fr));
  gap: 10px;
}
.node-quick-item {
  border: 1px dashed #cbd5e1;
  background: #f8fafc;
  border-radius: 8px;
  padding: 10px 12px;
  transition: all 0.15s ease;
}
.node-quick-item.online {
  border-style: solid;
  border-color: #a7f3d0;
  background: #ffffff;
}
.node-quick-top {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 4px;
}
.node-quick-label {
  font-size: 12px;
  color: #475569;
  margin-bottom: 8px;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.node-quick-foot {
  display: flex;
  justify-content: space-between;
  align-items: center;
}
</style>
