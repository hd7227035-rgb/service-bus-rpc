<script setup>
// 控制台入口：服务发现/RPC/主题三页。数据与部署配置见 CONSOLE_HANDOFF.md；主题页尚未验收。
import { computed, onMounted, onUnmounted, ref } from 'vue'
import RpcTest from './RpcTest.vue'
import TopicManagement from './TopicManagement.vue'
const page = ref('services')

const live = ref([])
const history = ref([])
const health = ref([])
const healthTimeout = ref(90)
const eventSource = ref('not_configured')
const events = ref([])
const source = ref('not_configured')

const error = ref('')
const updated = ref('')
const loading = ref(false)
const filter = ref('')
const statusFilter = ref('all')
let timer
let controller

const onlineMethods = computed(() => new Set(live.value.map(row => row.method)).size)
const liveNodes = computed(() => new Set(live.value.map(row => `${row.host}:${row.port}`)).size)
const shownLive = computed(() => live.value.filter(row => row.method.includes(filter.value)))
const shownHistory = computed(() => history.value.filter(row =>
  row.method.includes(filter.value) && (statusFilter.value === 'all' || row.status === statusFilter.value)))

async function readJson(path, signal) {
  const response = await fetch(path, { cache: 'no-store', signal })
  if (!response.ok) throw new Error(`${path} 返回 HTTP ${response.status}`)
  return response.json()
}
async function refresh() {
  if (loading.value) return
  loading.value = true
  controller = new AbortController()
  const timeout = setTimeout(() => controller.abort(), 5000)
  try {
    const [discovery, services, eventData, healthData] = await Promise.all([
      readJson('/api/discovery', controller.signal),
      readJson('/api/services', controller.signal),
      readJson('/api/events', controller.signal),
      readJson('/api/health', controller.signal)
    ])
    live.value = discovery.providers ?? []
    history.value = services.services ?? []
    events.value = eventData.events ?? []
    health.value = healthData.providers ?? []
    healthTimeout.value = healthData.timeout_seconds ?? 90
    source.value = services.source
    eventSource.value = eventData.source ?? 'not_configured'
    updated.value = new Date().toLocaleTimeString()
    error.value = ''
  } catch (e) {
    live.value = []; history.value = []; events.value = []; health.value = []; updated.value = ''
    error.value = e.name === 'AbortError' ? '请求超时，请检查注册中心是否在运行' : e.message
  } finally {
    clearTimeout(timeout); loading.value = false
  }
}
onMounted(() => { refresh(); timer = setInterval(refresh, 3000) })
onUnmounted(() => { clearInterval(timer); controller?.abort() })
</script>

<template>
  <div class="shell">
    <aside class="sidebar">
      <div class="brand"><span class="brand-mark">S</span><div>ServiceBus<small>RPC · 控制台</small></div></div>
      <div class="nav-label">工作空间</div>
      <button class="nav-item" :class="{ active: page === 'services' }" @click="page = 'services'"><span>◈</span> 服务注册与发现</button>
      <button class="nav-item" :class="{ active: page === 'rpc' }" @click="page = 'rpc'"><span>⌘</span> RPC 调用测试</button>
      <button class="nav-item" :class="{ active: page === 'topic' }" @click="page = 'topic'"><span>◎</span> 主题发布订阅</button>
      <div class="sidebar-bottom"><span class="status-dot"></span> 本地开发环境</div>
    </aside>
    <main class="content">
      <header class="topbar"><div class="breadcrumb">控制台 <span>/</span> {{ page === 'rpc' ? 'RPC 调用测试' : page === 'topic' ? '主题发布订阅' : '服务注册与发现' }}</div><span class="env-badge">LOCAL</span></header>
      <div class="page">
        <RpcTest v-if="page === 'rpc'" :providers="live" />
        <TopicManagement v-else-if="page === 'topic'" />
        <template v-else>
        <div class="heading"><div><div class="eyebrow">SERVICE DISCOVERY</div><h1>服务注册与发现</h1><p>观察当前可发现的服务节点及节点注册状态。数据均来自运行中的注册中心。</p></div><button @click="refresh" :disabled="loading">{{ loading ? '正在同步…' : '↻ 刷新数据' }}</button></div>
        <div v-if="error" class="alert" role="alert">连接异常：{{ error }}。请先启动注册中心，再刷新。</div>
        <div v-else class="sync"><span class="status-dot"></span>{{ updated ? `最近同步 ${updated} · 每 3 秒自动更新` : '正在读取…' }}</div>
        <section class="stats">
          <article class="stat"><div class="stat-label">可发现的方法</div><strong>{{ onlineMethods }}</strong><span>当前进程中的活连接</span></article>
          <article class="stat"><div class="stat-label">在线节点</div><strong>{{ liveNodes }}</strong><span>按地址去重</span></article>
          <article class="stat"><div class="stat-label">历史注册记录</div><strong>{{ history.length }}</strong><span>{{ source === 'not_configured' ? '未配置 MySQL' : 'MySQL 存储快照' }}</span></article>
        </section>
        <section class="panel"><div class="panel-head"><div><h2>当前可发现的提供者 <span class="count">{{ live.length }}</span></h2><p>来源：注册中心当前的活连接。客户端服务发现以此为准。</p></div><label class="search">搜索方法 <input v-model="filter" placeholder="例如 add" /></label></div>
          <div class="table-wrap discovery-table-wrap"><table><thead><tr><th>服务方法</th><th>主机地址</th><th>端口</th><th>可用状态</th></tr></thead><tbody>
            <tr v-for="row in shownLive" :key="`${row.method}-${row.host}-${row.port}`"><td><b>{{ row.method }}</b></td><td class="mono">{{ row.host }}</td><td class="mono">{{ row.port }}</td><td><span class="pill online">● 可发现</span></td></tr>
            <tr v-if="!shownLive.length"><td colspan="4" class="empty">{{ filter ? '没有匹配的在线服务' : '暂无可发现服务。启动服务端并注册后会自动出现。' }}</td></tr>
          </tbody></table></div>
        </section>
        <section class="panel"><div class="panel-head"><div><h2>心跳与健康状态 <span class="count">{{ health.length }}</span></h2><p>保留在线、超时和断开节点的最近心跳结果；超过 {{ healthTimeout }} 秒无心跳后节点会从“当前可发现”中剔除。</p></div></div>
          <div class="table-wrap health-table-wrap"><table><thead><tr><th>方法</th><th>节点</th><th>最近心跳</th><th>健康状态</th></tr></thead><tbody>
            <tr v-for="row in health" :key="`${row.method}-${row.host}-${row.port}`"><td><b>{{ row.method }}</b></td><td class="mono">{{ row.host }}:{{ row.port }}</td><td>{{ row.last_seen_ms < 1000 ? '刚刚' : `${Math.floor(row.last_seen_ms / 1000)} 秒前` }}</td><td><span class="pill" :class="row.status === 'healthy' ? 'online' : 'offline'">● {{ row.status === 'healthy' ? '健康' : row.status === 'timeout' ? '心跳超时' : '已断开' }}</span></td></tr>
            <tr v-if="!health.length"><td colspan="4" class="empty">暂无心跳检测记录</td></tr>
          </tbody></table></div>
        </section>

        <section class="panel"><div class="panel-head"><div><h2>节点注册状态 <span class="count">{{ shownHistory.length }}</span></h2><p>来源：数据库持久化状态；存储故障时可能滞后，不作为服务发现依据。</p></div><label class="search">状态 <select v-model="statusFilter"><option value="all">全部</option><option value="online">在线</option><option value="offline">离线</option></select></label></div>
          <div class="table-wrap"><table><thead><tr><th>服务方法</th><th>主机地址</th><th>端口</th><th>记录状态</th></tr></thead><tbody>
            <tr v-for="row in shownHistory" :key="`${row.method}-${row.host}-${row.port}`"><td><b>{{ row.method }}</b></td><td class="mono">{{ row.host }}</td><td class="mono">{{ row.port }}</td><td><span class="pill" :class="row.status">● {{ row.status === 'online' ? '在线' : '离线' }}</span></td></tr>
            <tr v-if="!shownHistory.length"><td colspan="4" class="empty">{{ source === 'not_configured' ? '未配置持久化存储' : '暂无匹配的历史记录' }}</td></tr>
          </tbody></table></div>
        </section>
        <section class="panel"><div class="panel-head"><div><h2>节点事件流 <span class="count">{{ events.length }}</span></h2><p>按时间倒序显示最近的上线与下线事件。</p></div></div>
          <div class="table-wrap"><table><thead><tr><th>时间</th><th>方法</th><th>节点</th><th>事件</th></tr></thead><tbody>
            <tr v-for="event in events" :key="event.id"><td class="mono">{{ event.occurred_at }}</td><td><b>{{ event.method }}</b></td><td class="mono">{{ event.host }}:{{ event.port }}</td><td><span class="pill" :class="event.type === 'online' ? 'online' : 'offline'">● {{ event.type === 'online' ? '上线' : '下线' }}</span></td></tr>
            <tr v-if="!events.length"><td colspan="4" class="empty">{{ eventSource === 'not_configured' ? '未配置事件持久化' : '暂无节点事件' }}</td></tr>
          </tbody></table></div>
        </section>
        <footer>服务发现与 RPC 调用来自运行中的服务；主题管理需启动主题服务及订阅客户端。</footer>
        </template>
      </div>
    </main>
  </div>
</template>
