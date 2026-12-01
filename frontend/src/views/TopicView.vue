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

// 对话框状态（支持以任意客户端身份对等创建主题 & 广播发布）
const createVisible = ref(false)
const createActorPort = ref('server') // 'server' | number
const newTopicName = ref('')

const publishVisible = ref(false)
const publishActorPort = ref('server') // 'server' | number
const publishTopicName = ref('')
const publishContent = ref('')
const tagSenderInMessage = ref(true)

const historyVisible = ref(false)
const historyTopic = ref('')
const historyMessages = ref([])
const historyLoading = ref(false)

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

function openCreate(client = null) {
  createActorPort.value = client ? client.port : 'server'
  newTopicName.value = ''
  createVisible.value = true
}

async function handleCreateTopic() {
  const name = newTopicName.value.trim()
  if (!name) return ElMessage.warning('请输入主题名称')
  busy.value = true
  try {
    const isServer = createActorPort.value === 'server'
    const res = isServer
      ? await api.createTopic(name)
      : await api.createTopicByClient(createActorPort.value, name)
    if (!res.success) throw new Error(res.error || '创建主题失败')
    const actorName = isServer
      ? 'TopicServer 控制台'
      : (clients.value.find(c => c.port === createActorPort.value)?.name || `:${createActorPort.value}`)
    ElMessage.success(`已由「${actorName}」创建主题 "${name}"`)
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

function openPublish(topic = '', client = null) {
  publishActorPort.value = client ? client.port : 'server'
  publishTopicName.value = topic || (topics.value[0]?.topic || '')
  publishContent.value = ''
  publishVisible.value = true
}

async function handlePublish() {
  if (!publishTopicName.value) return ElMessage.warning('请选择目标主题')
  const rawMsg = publishContent.value.trim()
  if (!rawMsg) return ElMessage.warning('请输入要广播的消息内容')
  busy.value = true
  try {
    const isServer = publishActorPort.value === 'server'
    const actorName = isServer
      ? '控制台'
      : (clients.value.find(c => c.port === publishActorPort.value)?.name || `:${publishActorPort.value}`)
    const finalMsg = (!isServer && tagSenderInMessage.value)
      ? `[来自 ${actorName}] ${rawMsg}`
      : rawMsg
    const res = isServer
      ? await api.publishTopic(publishTopicName.value, finalMsg)
      : await api.publishTopicByClient(publishActorPort.value, publishTopicName.value, finalMsg)
    if (!res.success) throw new Error(res.error || '发布失败')
    ElMessage.success(`「${actorName}」已向 "${publishTopicName.value}" 广播消息`)
    publishVisible.value = false
    publishContent.value = ''
    await refreshAll()
  } catch (e) {
    ElMessage.error(e.message)
  } finally {
    busy.value = false
  }
}

async function openTopicHistory(topicName) {
  historyTopic.value = topicName
  historyMessages.value = []
  historyVisible.value = true
  historyLoading.value = true
  try {
    const data = await api.getTopicMessages(topicName)
    historyMessages.value = data.messages || []
  } catch (e) {
    ElMessage.error(`读取历史广播失败: ${e.message}`)
  } finally {
    historyLoading.value = false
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
        <p class="page-subtitle">支持全局主题治理、多客户端对等创建/广播发布、MySQL 广播历史回溯与同屏实时推送验证。</p>
      </div>
      <div class="page-actions">
        <el-button type="primary" :disabled="!serverOnline" @click="openCreate(null)">+ 创建主题</el-button>
        <el-button type="success" plain :disabled="!serverOnline || !topics.length" @click="openPublish('', null)">广播发布消息</el-button>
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
          style="font-size: 1.3125rem; margin-block: 0.125rem;"
        >
          <svg v-if="serverOnline" width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z" clip-rule="evenodd" />
          </svg>
          <svg v-else width="18" height="18" viewBox="0 0 20 20" fill="currentColor" aria-hidden="true">
            <path fill-rule="evenodd" d="M10 18a8 8 0 100-16 8 8 0 000 16zM8.28 7.22a.75.75 0 00-1.06 1.06L8.94 10l-1.72 1.72a.75.75 0 101.06 1.06L10 11.06l1.72 1.72a.75.75 0 101.06-1.06L11.06 10l1.72-1.72a.75.75 0 00-1.06-1.06L10 8.94 8.28 7.22z" clip-rule="evenodd" />
          </svg>
          <span>{{ serverOnline ? '在线运行' : '离线' }}</span>
        </span>
        <span class="kpi-meta">Broker 中心节点 (:18086)</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">活跃主题总数</span>
        <span class="kpi-value">{{ topics.length }}</span>
        <span class="kpi-meta">{{ topicSource.includes('mysql') ? '实时状态 + MySQL 持久化' : '主题服务内存快照' }}</span>
      </div>
      <div class="kpi-cell">
        <span class="kpi-label">在线对等客户端</span>
        <span class="kpi-value">{{ clients.filter(c => c.online).length }} / {{ clients.length }}</span>
        <span class="kpi-meta">每个客户端均可独立建主题、发布与订阅</span>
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
          <p class="panel-sub">支持点击「历史消息」回溯持久化广播记录</p>
        </div>
        <span class="sync-pill mono">127.0.0.1:18086</span>
      </div>
      <el-table :data="topics" stripe empty-text="当前暂无主题，点击右上角或任意客户端卡片内的「建主题」即可创建">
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
        <el-table-column label="操作" width="245">
          <template #default="{ row }">
            <el-button size="small" type="primary" plain @click="openPublish(row.topic, null)">发布</el-button>
            <el-button size="small" plain @click="openTopicHistory(row.topic)">历史消息</el-button>
            <el-button size="small" type="danger" plain @click="handleDeleteTopic(row.topic)">删除</el-button>
          </template>
        </el-table-column>
      </el-table>
    </section>

    <!-- 多客户端同屏对等协同监控面板 -->
    <section aria-labelledby="clients-heading">
      <div class="section-bar">
        <div>
          <h2 id="clients-heading" class="panel-title">多客户端对等发布与订阅实时监控面板</h2>
          <p class="panel-sub">每个客户端既可点击「建主题 / 发广播」作为发送方，也可点击下方主题标签订阅接收推送</p>
        </div>
      </div>

      <div v-if="!clients.length" class="panel panel-body">
        <el-empty description="未检测到在线客户端 (19001~19003)，请先运行 scripts/start_topic_clients.sh" />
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
                {{ c.online ? '● 在线' : '✕ 离线' }}
              </span>
              <span class="sync-pill tabular">收 {{ c.messages }} 条</span>
            </div>
          </div>

          <div class="panel-body client-body">
            <!-- 对等发送操作条 -->
            <div class="peer-action-bar">
              <el-button size="small" plain :disabled="!c.online || !serverOnline" @click="openCreate(c)">
                + 建主题
              </el-button>
              <el-button size="small" type="primary" plain :disabled="!c.online || !serverOnline || !topics.length" @click="openPublish('', c)">
                以此端发广播
              </el-button>
            </div>

            <div class="sub-manage-block">
              <div class="sub-block-label">快速订阅管理（点击切换）：</div>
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
        <el-table-column prop="created_at" label="时间" width="182" class-name="mono tabular" />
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
    <el-dialog v-model="createVisible" title="创建新主题" width="430px">
      <el-form label-position="top" @submit.prevent="handleCreateTopic">
        <el-form-item label="发起客户端身份">
          <el-select v-model="createActorPort" style="width: 100%;">
            <el-option label="TopicServer 控制台" value="server" />
            <el-option
              v-for="c in clients"
              :key="c.port"
              :label="`${c.name} (:${c.port})`"
              :value="c.port"
              :disabled="!c.online"
            />
          </el-select>
        </el-form-item>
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
    <el-dialog v-model="publishVisible" title="广播主题消息" width="470px">
      <el-form label-position="top">
        <el-form-item label="发送方身份">
          <el-select v-model="publishActorPort" style="width: 100%;">
            <el-option label="TopicServer 控制台" value="server" />
            <el-option
              v-for="c in clients"
              :key="c.port"
              :label="`${c.name} (:${c.port})`"
              :value="c.port"
              :disabled="!c.online"
            />
          </el-select>
        </el-form-item>
        <el-form-item label="目标主题">
          <el-select v-model="publishTopicName" style="width: 100%;">
            <el-option v-for="t in topics" :key="t.topic" :label="`${t.topic} (${t.subscribers} 个订阅者)`" :value="t.topic" />
          </el-select>
        </el-form-item>
        <el-form-item label="消息正文">
          <el-input v-model="publishContent" type="textarea" :rows="4" placeholder="输入广播给所有订阅者的消息内容..." />
        </el-form-item>
        <el-checkbox v-if="publishActorPort !== 'server'" v-model="tagSenderInMessage" size="small">
          在消息正文前自动附带发送方标识（如 [来自 Client-1]）
        </el-checkbox>
      </el-form>
      <template #footer>
        <el-button @click="publishVisible = false">取消</el-button>
        <el-button type="primary" :loading="busy" @click="handlePublish">立即广播发送</el-button>
      </template>
    </el-dialog>

    <!-- 主题持久化历史广播弹窗 -->
    <el-dialog v-model="historyVisible" :title="`历史广播记录 · ${historyTopic}`" width="640px">
      <el-table v-loading="historyLoading" :data="historyMessages" size="small" max-height="340" empty-text="该主题暂无持久化广播记录">
        <el-table-column prop="published_at" label="发布时间" width="176" class-name="mono tabular" />
        <el-table-column prop="publisher" label="来源" width="105" />
        <el-table-column prop="message" label="消息内容" min-width="240" />
      </el-table>
      <template #footer>
        <el-button @click="historyVisible = false">关闭</el-button>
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
  font-size: 1rem;
  font-weight: 600;
  color: var(--text-primary);
}

.client-port {
  font-size: 0.8125rem;
  color: var(--text-muted);
}

.client-head-badges {
  display: flex;
  align-items: center;
  gap: 0.375rem;
}

.peer-action-bar {
  display: flex;
  gap: 0.5rem;
  margin-block-end: 0.875rem;
}

.peer-action-bar :deep(.el-button + .el-button) {
  margin-left: 0;
}

.sub-manage-block {
  margin-block-end: 0.875rem;
}

.sub-block-label {
  font-size: 0.8125rem;
  color: var(--text-muted);
  margin-block-end: 0.375rem;
}

.empty-hint {
  font-size: 0.8125rem;
  color: var(--text-muted);
}

.sub-tags-wrap {
  display: flex;
  flex-wrap: wrap;
  gap: 0.375rem;
}

.sub-tags-wrap :deep(.el-check-tag) {
  font-size: 0.8125rem;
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
  font-size: 0.8125rem;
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
  font-size: 0.8125rem;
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
  font-size: 0.8125rem;
  color: var(--text-muted);
  margin-block-end: 0.25rem;
}

.msg-body {
  font-size: 0.875rem;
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
