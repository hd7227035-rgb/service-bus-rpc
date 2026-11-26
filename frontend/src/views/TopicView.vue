<script setup>
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { api } from '../api'

const serverOnline = ref(false)
const topicSource = ref('not_configured')
const topics = ref([])
const clients = ref([])
const events = ref([])
const error = ref('')

// 局部状态映射: port -> { subscriptions: string[], messages: any[] }
const clientState = ref({})

// 对话框状态
const createVisible = ref(false)
const newTopicName = ref('')
const publishVisible = ref(false)
const publishTopicName = ref('')
const publishContent = ref('')
const busy = ref(false)

let timer = null

async function refreshAll() {
  try {
    const [topicData, eventData, clientData] = await Promise.all([
      api.getTopics(),
      api.getTopicEvents(),
      api.getTopicClients()
    ])
    serverOnline.value = Boolean(topicData.server_online)
    topics.value = topicData.topics || []
    topicSource.value = topicData.source || 'not_configured'
    events.value = eventData.events || []
    const clientRows = clientData.clients || []
    clients.value = clientRows

    // 并行拉取每个客户端的订阅和实时消息
    const activeTopicSet = new Set(topics.value.map(t => t.topic))
    const details = await Promise.all(
      clientRows.map(async (c) => {
        try {
          const [subs, msgs] = await Promise.all([
            api.getClientSubscriptions(c.port),
            api.getClientMessages(c.port)
          ])
          // 若服务端主题已被删除，过滤掉过期展示以保持视图一致
          const cleanSubs = Array.isArray(subs) ? subs.filter(t => !serverOnline.value || activeTopicSet.has(t)) : []
          return [c.port, { subscriptions: cleanSubs, messages: Array.isArray(msgs) ? msgs : [] }]
        } catch {
          return [c.port, clientState.value[c.port] || { subscriptions: [], messages: [] }]
        }
      })
    )
    const nextState = {}
    for (const [port, state] of details) nextState[port] = state
    clientState.value = nextState
    error.value = ''
  } catch (e) {
    error.value = e.message
  }
}

onMounted(() => {
  refreshAll()
  timer = setInterval(refreshAll, 2000)
  window.addEventListener('servicebus:refresh', refreshAll)
})

onUnmounted(() => {
  clearInterval(timer)
  window.removeEventListener('servicebus:refresh', refreshAll)
})

const totalSubscriptions = computed(() =>
  clients.value.reduce((sum, c) => sum + (clientState.value[c.port]?.subscriptions?.length || 0), 0)
)

async function handleCreateTopic() {
  const name = newTopicName.value.trim()
  if (!name) return ElMessage.warning('请输入主题名称')
  busy.value = true
  try {
    const res = await api.createTopic(name)
    if (!res.success) throw new Error(res.error || '创建主题失败')
    ElMessage.success(`主题 "${name}" 创建成功`)
    createVisible.value = false
    newTopicName.value = ''
    await refreshAll()
  } catch (e) {
    ElMessage.error(e.message)
  } finally {
    busy.value = false
  }
}

async function handleDeleteTopic(topic) {
  try {
    await ElMessageBox.confirm(`确认删除全局主题 "${topic}" 吗？所有相关订阅将被解除。`, '删除确认', {
      type: 'warning',
      confirmButtonText: '确认删除',
      cancelButtonText: '取消'
    })
    const res = await api.deleteTopic(topic)
    if (!res.success) throw new Error(res.error || '删除主题失败')
    ElMessage.success(`主题 "${topic}" 已删除`)
    await refreshAll()
  } catch (e) {
    if (e !== 'cancel') ElMessage.error(e.message)
  }
}

function openPublish(topic = '') {
  publishTopicName.value = topic || (topics.value[0]?.topic || '')
  publishContent.value = ''
  publishVisible.value = true
}

async function handlePublish() {
  if (!publishTopicName.value) return ElMessage.warning('请选择目标主题')
  const msg = publishContent.value.trim()
  if (!msg) return ElMessage.warning('请输入要广播的消息内容')
  busy.value = true
  try {
    const res = await api.publishTopic(publishTopicName.value, msg)
    if (!res.success) throw new Error(res.error || '发布失败')
    ElMessage.success(`消息已发布到主题 "${publishTopicName.value}"`)
    publishVisible.value = false
    publishContent.value = ''
    await refreshAll()
  } catch (e) {
    ElMessage.error(e.message)
  } finally {
    busy.value = false
  }
}

function isSubscribed(port, topic) {
  return (clientState.value[port]?.subscriptions || []).includes(topic)
}

async function toggleSubscription(client, topic) {
  const subscribed = isSubscribed(client.port, topic)
  try {
    const res = subscribed
      ? await api.unsubscribeClient(client.port, topic)
      : await api.subscribeClient(client.port, topic)
    if (!res.success) throw new Error(res.error || '操作失败')
    ElMessage.success(`${client.name} 已${subscribed ? '取消订阅' : '订阅'} "${topic}"`)
    await refreshAll()
  } catch (e) {
    ElMessage.error(e.message)
  }
}

async function clearClientMsgs(client) {
  try {
    await api.clearClientMessages(client.port)
    await refreshAll()
  } catch (e) {
    ElMessage.error(e.message)
  }
}
</script>

<template>
  <div class="page-container">
    <header class="page-header">
      <div>
        <h1 class="page-title">主题发布订阅</h1>
        <p class="page-subtitle">支持全局主题治理、实时消息广播，以及多订阅客户端同屏推送效果验证。</p>
      </div>
      <div class="page-actions">
        <el-button type="primary" :disabled="!serverOnline" @click="createVisible = true">+ 创建主题</el-button>
        <el-button type="success" plain :disabled="!serverOnline || !topics.length" @click="openPublish('')">广播发布消息</el-button>
        <el-button @click="refreshAll">刷新</el-button>
      </div>
    </header>

    <el-alert
      v-if="!serverOnline"
      title="TopicServer 主题中心未连接（127.0.0.1:18086），请运行一键启动脚本或 ./build/topic_server 18086 mysql"
      type="warning"
      show-icon
    />
    <el-alert v-if="error" :title="error" type="error" show-icon />

    <!-- 四格集成指标带 -->
    <section class="panel kpi-strip" aria-label="Pub/Sub 运行指标">
      <div class="kpi-cell">
        <span class="kpi-label">TopicServer 状态</span>
        <span
          class="kpi-value status-chip"
          :class="serverOnline ? 'status-ok' : 'status-err'"
          style="font-size: 1.25rem; margin-block: 0.125rem;"
        >
          <svg v-if="serverOnline" width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z" clip-rule="evenodd" />
          </svg>
          <svg v-else width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zM8.28 7.22a.75.75 0 00-1.06 1.06L8.94 10l-1.72 1.72a.75.75 0 101.06 1.06L10 11.06l1.72 1.72a.75.75 0 101.06-1.06L11.06 10l1.72-1.72a.75.75 0 00-1.06-1.06L10 8.94 8.28 7.22z" clip-rule="evenodd" />
          </svg>
          <span>{{ serverOnline ? '在线运行' : '离线' }}</span>
        </span>
        <span class="kpi-meta">基于主题服务端实时健康探针</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">活跃主题总数</span>
        <span class="kpi-value">{{ topics.length }}</span>
        <span class="kpi-meta">{{ topicSource.includes('mysql') ? '实时状态 + MySQL 持久化' : '主题服务内存快照' }}</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">在线订阅客户端</span>
        <span class="kpi-value">{{ clients.filter(c => c.online).length }} / {{ clients.length }}</span>
        <span class="kpi-meta">本机受控订阅节点集群</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">当前活跃订阅关系</span>
        <span class="kpi-value">{{ totalSubscriptions }}</span>
        <span class="kpi-meta">多对多主题订阅映射总计</span>
      </div>
    </section>

    <!-- 全局主题列表 -->
    <section class="panel" aria-labelledby="topics-heading">
      <div class="panel-header">
        <div>
          <h2 id="topics-heading" class="panel-title">全局主题列表（实时同步自 TopicServer）</h2>
          <p class="panel-sub">创建与消息广播直连原生 TopicClient TCP 协议</p>
        </div>
        <span class="sync-pill mono">127.0.0.1:18086</span>
      </div>
      <el-table :data="topics" stripe empty-text="当前暂无主题，点击右上角「+ 创建主题」即可创建">
        <el-table-column prop="topic" label="主题名称" min-width="160">
          <template #default="{ row }">
            <span class="status-pill pill-accent mono">{{ row.topic }}</span>
          </template>
        </el-table-column>
        <el-table-column prop="subscribers" label="订阅者数" width="100" class-name="tabular" />
        <el-table-column prop="messages" label="广播消息数" width="110" class-name="tabular" />
        <el-table-column prop="last_published" label="最近发布时间" min-width="175" class-name="mono tabular">
          <template #default="{ row }">{{ row.last_published || '-' }}</template>
        </el-table-column>
        <el-table-column label="操作" width="165">
          <template #default="{ row }">
            <el-button size="small" type="primary" plain @click="openPublish(row.topic)">发布</el-button>
            <el-button size="small" type="danger" plain @click="handleDeleteTopic(row.topic)">删除</el-button>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 多客户端同屏实时监控面板 -->
    <section aria-labelledby="clients-heading">
      <div class="section-bar">
        <div>
          <h2 id="clients-heading" class="panel-title">订阅客户端同屏实时监控面板</h2>
          <p class="panel-sub">点击主题标签即可订阅 / 退订；建议让前两个客户端订阅同一主题、第三个不订阅，以便同屏对比推送</p>
        </div>
      </div>

      <div v-if="!clients.length" class="panel panel-body">
        <el-empty description="未检测到在线订阅客户端 (19001~19003)，请先运行 scripts/start_topic_clients.sh" />
      </div>

      <div v-else class="clients-grid">
        <article v-for="c in clients" :key="c.port" class="panel client-panel">
          <div class="panel-header">
            <div class="client-head-id">
              <strong class="client-name">{{ c.name }}</strong>
              <span class="mono tabular client-port">:{{ c.port }}</span>
            </div>
            <div class="client-head-badges">
              <span class="status-pill" :class="c.online ? 'pill-ok' : 'pill-err'">
                {{ c.online ? '● 已连接' : '✕ 离线' }}
              </span>
              <span class="sync-pill tabular">收 {{ c.messages }} 条</span>
            </div>
          </div>

          <div class="panel-body client-body">
            <div class="sub-manage-block">
              <div class="sub-block-label">快速订阅管理：</div>
              <div v-if="!topics.length" class="empty-hint">请先创建一个全局主题</div>
              <div v-else class="sub-tags-wrap">
                <el-check-tag
                  v-for="t in topics"
                  :key="t.topic"
                  :checked="isSubscribed(c.port, t.topic)"
                  @change="toggleSubscription(c, t.topic)"
                >
                  {{ isSubscribed(c.port, t.topic) ? '✓ ' : '+ ' }}{{ t.topic }}
                </el-check-tag>
              </div>
            </div>

            <div class="msg-box-head">
              <span>实时消息接收流</span>
              <el-button link size="small" type="info" @click="clearClientMsgs(c)">清空</el-button>
            </div>
            <div class="msg-feed">
              <div v-if="!(clientState[c.port]?.messages?.length)" class="msg-empty">
                暂无收到推送消息
              </div>
              <div v-for="m in clientState[c.port]?.messages || []" :key="m.id || `${m.time}-${m.message}`" class="msg-item">
                <div class="msg-meta">
                  <span class="status-pill pill-accent mono">{{ m.topic }}</span>
                  <span class="mono tabular">{{ m.time }}</span>
                </div>
                <div class="msg-body">{{ m.message }}</div>
              </div>
            </div>
          </div>
        </article>
      </div>
    </section>

    <!-- 主题操作事件流 -->
    <section class="panel" aria-labelledby="topic-events-heading">
      <div class="panel-header">
        <h2 id="topic-events-heading" class="panel-title">主题操作全局事件流</h2>
        <span class="sync-pill">{{ topicSource.includes('mysql') ? 'MySQL' : '内存' }}</span>
      </div>
      <el-table :data="events" size="small" max-height="240" empty-text="暂无主题事件">
        <el-table-column prop="created_at" label="时间" width="180" class-name="mono tabular" />
        <el-table-column prop="topic" label="主题" width="160" class-name="mono" />
        <el-table-column prop="type" label="动作" width="120">
          <template #default="{ row }">
            <span
              class="status-pill"
              :class="row.type === 'deleted' ? 'pill-err' : row.type === 'published' ? 'pill-ok' : 'pill-accent'"
            >
              {{ row.type }}
            </span>
          </template>
        </el-table-column>
        <el-table-column prop="data" label="详情" min-width="200" />
      </el-table>
    </section>

    <!-- 创建主题对话框 -->
    <el-dialog v-model="createVisible" title="创建新主题" width="400px">
      <el-form @submit.prevent="handleCreateTopic">
        <el-form-item label="主题名称">
          <el-input v-model="newTopicName" placeholder="例如：order_events / system_alerts" autofocus />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="createVisible = false">取消</el-button>
        <el-button type="primary" :loading="busy" @click="handleCreateTopic">确认创建</el-button>
      </template>
    </el-dialog>

    <!-- 发布消息对话框 -->
    <el-dialog v-model="publishVisible" title="广播主题消息" width="460px">
      <el-form label-position="top">
        <el-form-item label="目标主题">
          <el-select v-model="publishTopicName" style="width: 100%;">
            <el-option v-for="t in topics" :key="t.topic" :label="`${t.topic} (${t.subscribers} 个订阅者)`" :value="t.topic" />
          </el-select>
        </el-form-item>
        <el-form-item label="消息正文">
          <el-input v-model="publishContent" type="textarea" :rows="4" placeholder="输入广播给所有订阅者的消息内容..." />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="publishVisible = false">取消</el-button>
        <el-button type="primary" :loading="busy" @click="handlePublish">立即广播发送</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<style scoped>
.section-bar {
  margin-block-end: 0.75rem;
}

.clients-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 1rem;
}

.client-head-id {
  display: flex;
  align-items: baseline;
  gap: 0.375rem;
}

.client-name {
  font-size: 0.9375rem;
  font-weight: 600;
  color: var(--text-primary);
}

.client-port {
  font-size: 0.75rem;
  color: var(--text-muted);
}

.client-head-badges {
  display: flex;
  align-items: center;
  gap: 0.375rem;
}

.sub-manage-block {
  margin-block-end: 0.875rem;
}

.sub-block-label {
  font-size: 0.75rem;
  color: var(--text-muted);
  margin-block-end: 0.375rem;
}

.empty-hint {
  font-size: 0.75rem;
  color: var(--text-muted);
}

.sub-tags-wrap {
  display: flex;
  flex-wrap: wrap;
  gap: 0.375rem;
}

.sub-tags-wrap :deep(.el-check-tag) {
  font-size: 0.75rem;
  font-weight: 500;
  border-radius: 999px;
  border: 1px solid var(--border-hairline);
  background: var(--bg-subtle);
  color: var(--text-secondary);
}

.sub-tags-wrap :deep(.el-check-tag.is-checked) {
  background: var(--accent-soft);
  border-color: #a8c7fa;
  color: var(--accent-ink);
  font-weight: 600;
}

.msg-box-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 0.75rem;
  color: var(--text-muted);
  margin-block-end: 0.375rem;
}

.msg-feed {
  background: var(--bg-subtle);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  height: 12.5rem;
  overflow-y: auto;
  padding: 0.5rem;
}

.msg-empty {
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 0.75rem;
  color: var(--text-muted);
}

.msg-item {
  background: var(--bg-surface);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-sm);
  padding: 0.5rem 0.625rem;
  margin-block-end: 0.5rem;
}

.msg-item:last-child {
  margin-block-end: 0;
}

.msg-meta {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 0.75rem;
  color: var(--text-muted);
  margin-block-end: 0.25rem;
}

.msg-body {
  font-size: 0.8125rem;
  color: var(--text-primary);
  word-break: break-word;
}

@media (max-width: 1120px) {
  .clients-grid {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
}

@media (max-width: 720px) {
  .clients-grid {
    grid-template-columns: 1fr;
  }
}
</style>
