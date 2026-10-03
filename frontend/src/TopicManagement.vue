<script setup>
// 主题页尚未完成用户验收：客户端经注册中心端口探测发现，主题/事件依赖与主题服务共用 MySQL；已知风险见 CONSOLE_HANDOFF.md。
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'

// 客户端由注册中心探测配置端口的真实 HTTP 状态，不预填虚构客户端。
const clients = ref([])
const clientError = ref('')
const topicError = ref('')
const serverOnline = ref(false)
const clientUrl = (port, action) => `/api/topic-clients/${port}/${action}`
async function clientPost(port, action, payload) {
  const res = await fetch(clientUrl(port, action), {
    method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Service-Bus-Console': '1' },
    body: JSON.stringify(payload)
  })
  const data = await res.json()
  if (!res.ok || !data.success) throw new Error(data.error || `${action} 失败`)
  await Promise.all([refreshTopics(), refreshClients(), refreshEvents()])
}

// 当前选中的客户端
const selectedClient = ref(null)

// 主题列表
const topics = ref([])
const topicsSource = ref('not_configured')

// 消息流
const messages = ref([])

// 全局事件流
const events = ref([])
const eventsSource = ref('not_configured')

// UI状态
const topicFilter = ref('')
const messageFilter = ref('all')
const clientSearch = ref('')
const pauseMessages = ref(false)
const pauseEvents = ref(false)

// 定时器
let clientTimer, messageTimer, eventTimer, topicTimer

// 创建主题对话框
const showCreateDialog = ref(false)
const newTopicName = ref('')

// 发布消息对话框
const showPublishDialog = ref(false)
const publishTopic = ref('')
const publishMessage = ref('')

// 过滤后的客户端列表
const filteredClients = computed(() =>
  clients.value.filter(c => c.name.toLowerCase().includes(clientSearch.value.toLowerCase()))
)

// 当前客户端的主题列表（带订阅状态）
const clientTopics = computed(() => {
  if (!selectedClient.value) return []

  const subscriptions = new Set(selectedClient.value.subscriptionList || [])

  return topics.value.map(topic => ({
    ...topic,
    subscribed: subscriptions.has(topic.topic)
  })).filter(t => t.topic.includes(topicFilter.value))
})

// 过滤后的消息
const filteredMessages = computed(() => {
  if (messageFilter.value === 'all') return messages.value
  return messages.value.filter(m => m.topic === messageFilter.value)
})

// 消息中的主题列表（用于过滤）
const messageTopics = computed(() => [...new Set(messages.value.map(m => m.topic))])

// 刷新客户端状态
async function refreshClients() {
  try {
    const res = await fetch('/api/topic-clients', { cache: 'no-store' })
    if (!res.ok) throw new Error(`HTTP ${res.status}`)
    const rows = (await res.json()).clients || []
    const previous = new Map(clients.value.map(c => [c.port, c]))
    clients.value = rows.map(row => ({ ...row, subscriptionList: previous.get(row.port)?.subscriptionList || [], subscriptions: previous.get(row.port)?.subscriptions || 0 }))
    if (selectedClient.value) selectedClient.value = clients.value.find(c => c.port === selectedClient.value.port) || null
    const subscriptions = await Promise.all(clients.value.map(async c => {
      try {
        const r = await fetch(clientUrl(c.port, 'subscriptions'), { cache: 'no-store' })
        return r.ok ? await r.json() : []
      } catch { return [] }
    }))
    clients.value.forEach((c, i) => { c.subscriptionList = subscriptions[i]; c.subscriptions = subscriptions[i].length })
    serverOnline.value = clients.value.some(c => c.online)
    clientError.value = ''
  } catch (e) { clientError.value = `读取客户端失败：${e.message}`; clients.value = []; selectedClient.value = null; serverOnline.value = false }
}

// 刷新主题列表
async function refreshTopics() {
  try {
    const res = await fetch('/api/topics', { cache: 'no-store' })
    if (!res.ok) throw new Error(`HTTP ${res.status}`)
    const data = await res.json()
    topics.value = data.topics || []
    topicsSource.value = data.source || 'not_configured'
    topicError.value = ''
  } catch (e) {
    topicError.value = `读取主题失败：${e.message}`
    topics.value = []
  }
}

// 刷新当前客户端的消息
async function refreshMessages() {
  if (!selectedClient.value || pauseMessages.value) return
  try {
    const port = selectedClient.value.port
    const res = await fetch(clientUrl(port, 'messages'), { cache: 'no-store' })
    if (res.ok && selectedClient.value?.port === port) messages.value = await res.json()
  } catch (e) {
    console.error('获取消息失败:', e)
  }
}

// 刷新全局事件流
async function refreshEvents() {
  if (pauseEvents.value) return
  try {
    const res = await fetch('/api/topic-events', { cache: 'no-store' })
    if (res.ok) {
      const data = await res.json()
      events.value = data.events || []
      eventsSource.value = data.source || 'not_configured'
    }
  } catch (e) {
    console.error('获取事件失败:', e)
  }
}

// 选择客户端
function selectClient(client) {
  selectedClient.value = client
  messages.value = []
  messageFilter.value = 'all'
  refreshMessages()
}

// 订阅主题
async function subscribeTopic(topic) {
  if (!selectedClient.value) return
  try { await clientPost(selectedClient.value.port, 'subscribe', { topic }) }
  catch (e) { alert(e.message) }
}
async function unsubscribeTopic(topic) {
  if (!selectedClient.value) return
  try { await clientPost(selectedClient.value.port, 'unsubscribe', { topic }) }
  catch (e) { alert(e.message) }
}
async function createTopic() {
  if (!selectedClient.value || !newTopicName.value.trim()) return
  try {
    await clientPost(selectedClient.value.port, 'create-topic', { topic: newTopicName.value.trim() })
    showCreateDialog.value = false; newTopicName.value = ''
  } catch (e) { alert(e.message) }
}
async function deleteTopic(topic) {
  if (!selectedClient.value || !confirm(`确定全局删除主题 "${topic}" 吗？`)) return
  try { await clientPost(selectedClient.value.port, 'delete-topic', { topic }) }
  catch (e) { alert(e.message) }
}
async function publishMessageToTopic() {
  if (!selectedClient.value || !publishTopic.value || !publishMessage.value.trim()) return
  try {
    await clientPost(selectedClient.value.port, 'publish', { topic: publishTopic.value, message: publishMessage.value.trim() })
    showPublishDialog.value = false; publishTopic.value = ''; publishMessage.value = ''
    refreshMessages()
  } catch (e) { alert(e.message) }
}

// 打开发布对话框
function openPublishDialog(topic) {
  publishTopic.value = topic
  publishMessage.value = ''
  showPublishDialog.value = true
}

// 清空消息显示
function clearMessages() {
  messages.value = []
}

// 生命周期
onMounted(() => {
  refreshClients()
  refreshTopics()
  refreshEvents()
  clientTimer = setInterval(refreshClients, 3000)
  messageTimer = setInterval(refreshMessages, 2000)
  eventTimer = setInterval(refreshEvents, 5000)
  topicTimer = setInterval(refreshTopics, 5000)
})

onUnmounted(() => {
  clearInterval(clientTimer)
  clearInterval(messageTimer)
  clearInterval(eventTimer)
  clearInterval(topicTimer)
})

// 监听客户端切换
watch(selectedClient, () => {
  if (selectedClient.value) {
    refreshMessages()
  }
})
</script>

<template>
  <div class="heading">
    <div>
      <div class="eyebrow">TOPIC MANAGEMENT</div>
      <h1>主题发布订阅</h1>
      <p>管理主题订阅客户端，控制主题创建、订阅和消息发布。</p>
    </div>
  </div>

  <!-- 区域1: 主题服务端状态 -->
  <section class="stats">
    <article class="stat">
      <div class="stat-label">主题服务状态</div>
      <strong>{{ serverOnline ? '● 已连接' : '○ 未检测到已连接的客户端' }}</strong>
      <span>根据真实客户端连接状态推断；无客户端时无法判断服务端</span>
    </article>
    <article class="stat">
      <div class="stat-label">主题总数</div>
      <strong>{{ topics.length }}</strong>
      <span>{{ topicsSource === 'not_configured' ? '内存模式' : 'MySQL存储' }}</span>
    </article>
    <article class="stat">
      <div class="stat-label">活跃客户端</div>
      <strong>{{ clients.filter(c => c.online).length }}</strong>
      <span>共 {{ clients.length }} 个客户端</span>
    </article>
    <article class="stat">
      <div class="stat-label">订阅关系</div>
      <strong>{{ clients.reduce((sum, c) => sum + c.subscriptions, 0) }}</strong>
      <span>全局订阅总数</span>
    </article>
  </section>
  <div v-if="clientError || topicError" class="alert">{{ clientError }} {{ topicError }}</div>

  <!-- 区域2: 订阅客户端列表 -->
  <section class="panel">
    <div class="panel-head">
      <div>
        <h2>订阅客户端列表 <span class="count">{{ clients.length }}</span></h2>
        <p>点击选择客户端，下方将显示该客户端的主题管理和消息流。</p>
      </div>
      <label class="search">搜索 <input v-model="clientSearch" placeholder="客户端名称" /></label>
    </div>
    <div class="table-wrap client-table-wrap">
      <table>
        <thead>
          <tr>
            <th>客户端名称</th>
            <th>控制端口</th>
            <th>状态</th>
            <th>订阅数</th>
            <th>消息数</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody>
          <tr v-for="client in filteredClients" :key="client.port"
              :class="{ 'selected-row': selectedClient?.port === client.port }"
              @click="selectClient(client)">
            <td><b>{{ client.name }}</b></td>
            <td class="mono">{{ client.port }}</td>
            <td><span class="pill" :class="client.online ? 'online' : 'offline'">{{ client.online ? '● 在线' : '○ 离线' }}</span></td>
            <td>{{ client.subscriptions }}</td>
            <td>{{ client.messages }}</td>
            <td><button class="btn-sm" @click.stop="selectClient(client)">管理</button></td>
          </tr>
          <tr v-if="!filteredClients.length">
            <td colspan="6" class="empty">暂无客户端</td>
          </tr>
        </tbody>
      </table>
    </div>
  </section>

  <!-- 当前操作客户端提示 -->
  <div v-if="selectedClient" class="current-client">
    当前操作: <b>{{ selectedClient.name }}</b>
    <span class="mono">(127.0.0.1:{{ selectedClient.port }})</span>
    <span class="pill" :class="selectedClient.online ? 'online' : 'offline'">
      {{ selectedClient.online ? '● 在线' : '○ 离线' }}
    </span>
  </div>
  <div v-else class="alert">请先从上方选择一个客户端进行操作</div>

  <!-- 区域3: 主题管理 -->
  <section v-if="selectedClient" class="panel">
    <div class="panel-head">
      <div>
        <h2>主题管理 - {{ selectedClient.name }} <span class="count">{{ clientTopics.length }}</span></h2>
        <p>管理该客户端的主题订阅、发布和删除操作。</p>
      </div>
      <div class="panel-actions">
        <button @click="showCreateDialog = true" :disabled="!selectedClient.online">创建新主题</button>
        <button @click="refreshTopics">刷新</button>
        <label class="search">搜索 <input v-model="topicFilter" placeholder="主题名称" /></label>
      </div>
    </div>
    <div class="table-wrap topic-table-wrap">
      <table>
        <thead>
          <tr>
            <th>主题名称</th>
            <th>订阅状态</th>
            <th>全局订阅者</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody>
          <tr v-for="topic in clientTopics" :key="topic.topic">
            <td><b>{{ topic.topic }}</b></td>
            <td>
              <span v-if="topic.subscribed" class="pill online">✓ 已订阅</span>
              <span v-else class="pill">未订阅</span>
            </td>
            <td>{{ topic.subscribers }} 个客户端</td>
            <td class="action-buttons">
              <button v-if="topic.subscribed" class="btn-sm" @click="openPublishDialog(topic.topic)" :disabled="!selectedClient.online">发布</button>
              <button v-if="topic.subscribed" class="btn-sm btn-warn" @click="unsubscribeTopic(topic.topic)" :disabled="!selectedClient.online">取消订阅</button>
              <button v-if="!topic.subscribed" class="btn-sm" @click="subscribeTopic(topic.topic)" :disabled="!selectedClient.online">订阅</button>
              <button class="btn-sm btn-danger" @click="deleteTopic(topic.topic)" :disabled="!selectedClient.online">删除</button>
            </td>
          </tr>
          <tr v-if="!clientTopics.length">
            <td colspan="4" class="empty">{{ topicFilter ? '没有匹配的主题' : '暂无主题，请先创建主题' }}</td>
          </tr>
        </tbody>
      </table>
    </div>
  </section>

  <!-- 区域4: 消息流 -->
  <section v-if="selectedClient" class="panel">
    <div class="panel-head">
      <div>
        <h2>消息流 - {{ selectedClient.name }} <span class="count">{{ filteredMessages.length }}</span></h2>
        <p>显示该客户端收到的所有主题消息，按时间倒序排列。</p>
      </div>
      <div class="panel-actions">
        <button @click="clearMessages">清空显示</button>
        <button @click="pauseMessages = !pauseMessages">{{ pauseMessages ? '恢复刷新' : '暂停刷新' }}</button>
        <label class="search">
          过滤主题
          <select v-model="messageFilter">
            <option value="all">全部主题</option>
            <option v-for="topic in messageTopics" :key="topic" :value="topic">{{ topic }}</option>
          </select>
        </label>
      </div>
    </div>
    <div class="table-wrap message-table-wrap">
      <table>
        <thead>
          <tr>
            <th>时间</th>
            <th>主题</th>
            <th>消息内容</th>
          </tr>
        </thead>
        <tbody>
          <tr v-for="(msg, idx) in filteredMessages" :key="idx">
            <td class="mono">{{ msg.time }}</td>
            <td><b>{{ msg.topic }}</b></td>
            <td>{{ msg.message }}</td>
          </tr>
          <tr v-if="!filteredMessages.length">
            <td colspan="3" class="empty">{{ messageFilter === 'all' ? '暂无消息' : '该主题暂无消息' }}</td>
          </tr>
        </tbody>
      </table>
    </div>
  </section>

  <!-- 区域5: 全局主题操作事件流 -->
  <section class="panel">
    <div class="panel-head">
      <div>
        <h2>全局主题操作事件流 <span class="count">{{ events.length }}</span></h2>
        <p>记录所有客户端的主题操作事件（创建、删除、订阅、取消订阅、发布消息）。</p>
      </div>
      <div class="panel-actions">
        <button @click="refreshEvents">刷新</button>
        <button @click="pauseEvents = !pauseEvents">{{ pauseEvents ? '恢复刷新' : '暂停刷新' }}</button>
      </div>
    </div>
    <div class="table-wrap event-table-wrap">
      <table>
        <thead>
          <tr>
            <th>时间</th>
            <th>主题</th>
            <th>事件类型</th>
            <th>事件详情</th>
          </tr>
        </thead>
        <tbody>
          <tr v-for="event in events" :key="event.id">
            <td class="mono">{{ event.created_at }}</td>
            <td><b>{{ event.topic }}</b></td>
            <td>
              <span class="pill" :class="{
                'online': event.type === 'created' || event.type === 'subscribed',
                'offline': event.type === 'deleted' || event.type === 'unsubscribed'
              }">{{ event.type }}</span>
            </td>
            <td>{{ event.data || '-' }}</td>
          </tr>
          <tr v-if="!events.length">
            <td colspan="4" class="empty">{{ eventsSource === 'not_configured' ? '未配置事件持久化' : '暂无事件记录' }}</td>
          </tr>
        </tbody>
      </table>
    </div>
  </section>

  <!-- 创建主题对话框 -->
  <div v-if="showCreateDialog" class="dialog-overlay" @click.self="showCreateDialog = false">
    <div class="dialog">
      <h3>创建新主题</h3>
      <label>
        主题名称
        <input v-model="newTopicName" placeholder="例如: tech-news" maxlength="128" @keyup.enter="createTopic" />
      </label>
      <div class="dialog-actions">
        <button @click="createTopic" :disabled="!newTopicName.trim()">创建</button>
        <button @click="showCreateDialog = false">取消</button>
      </div>
    </div>
  </div>

  <!-- 发布消息对话框 -->
  <div v-if="showPublishDialog" class="dialog-overlay" @click.self="showPublishDialog = false">
    <div class="dialog">
      <h3>发布消息到主题: {{ publishTopic }}</h3>
      <label>
        消息内容
        <textarea v-model="publishMessage" placeholder="输入消息内容..." rows="5" maxlength="1024"></textarea>
      </label>
      <div class="dialog-actions">
        <button @click="publishMessageToTopic" :disabled="!publishMessage.trim()">发布</button>
        <button @click="showPublishDialog = false">取消</button>
      </div>
    </div>
  </div>
</template>

<style scoped>
.client-table-wrap, .topic-table-wrap, .message-table-wrap, .event-table-wrap {
  max-height: 300px;
  overflow-y: auto;
}

.client-table-wrap {
  max-height: 200px;
}

.selected-row {
  background: rgba(56, 189, 248, 0.1) !important;
  border-left: 3px solid #38BDF8;
}

.selected-row:hover {
  background: rgba(56, 189, 248, 0.15) !important;
}

.current-client {
  padding: 12px 20px;
  background: #1e293b;
  border: 1px solid #334155;
  border-radius: 8px;
  margin-bottom: 24px;
  font-size: 14px;
}

.current-client b {
  color: #38BDF8;
  margin: 0 8px;
}

.panel-actions {
  display: flex;
  gap: 12px;
  align-items: center;
}

.action-buttons {
  display: flex;
  gap: 8px;
  flex-wrap: wrap;
}

.btn-sm {
  padding: 4px 12px;
  font-size: 13px;
  background: #334155;
  border: 1px solid #475569;
  color: #F8FAFC;
  border-radius: 4px;
  cursor: pointer;
  transition: all 0.2s;
}

.btn-sm:hover:not(:disabled) {
  background: #475569;
  border-color: #64748b;
}

.btn-sm:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.btn-warn {
  background: #F59E0B;
  border-color: #F59E0B;
}

.btn-warn:hover:not(:disabled) {
  background: #D97706;
  border-color: #D97706;
}

.btn-danger {
  background: #EF4444;
  border-color: #EF4444;
}

.btn-danger:hover:not(:disabled) {
  background: #DC2626;
  border-color: #DC2626;
}

.dialog-overlay {
  position: fixed;
  top: 0;
  left: 0;
  right: 0;
  bottom: 0;
  background: rgba(0, 0, 0, 0.7);
  display: flex;
  align-items: center;
  justify-content: center;
  z-index: 1000;
}

.dialog {
  background: #1e293b;
  border: 1px solid #334155;
  border-radius: 8px;
  padding: 24px;
  min-width: 400px;
  max-width: 600px;
}

.dialog h3 {
  margin: 0 0 20px 0;
  color: #F8FAFC;
  font-size: 18px;
}

.dialog label {
  display: block;
  margin-bottom: 16px;
  color: #94A3B8;
  font-size: 14px;
}

.dialog input,
.dialog textarea {
  width: 100%;
  margin-top: 8px;
  padding: 10px;
  background: #0F172A;
  border: 1px solid #334155;
  border-radius: 4px;
  color: #F8FAFC;
  font-size: 14px;
}

.dialog-actions {
  display: flex;
  gap: 12px;
  justify-content: flex-end;
  margin-top: 20px;
}

.dialog-actions button {
  padding: 8px 20px;
}
</style>