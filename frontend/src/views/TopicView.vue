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
})

onUnmounted(() => {
  clearInterval(timer)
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
  <div>
    <div class="page-header">
      <div>
        <h1 class="page-title">主题发布订阅工作台 (Pub/Sub)</h1>
        <p class="page-subtitle">支持全局主题治理、实时消息广播，以及多订阅客户端同屏推送效果验证</p>
      </div>
      <el-space>
        <el-button type="primary" :disabled="!serverOnline" @click="createVisible = true">+ 创建主题</el-button>
        <el-button type="success" :disabled="!serverOnline || !topics.length" @click="openPublish('')">广播发布消息</el-button>
        <el-button @click="refreshAll">刷新</el-button>
      </el-space>
    </div>

    <el-alert
      v-if="!serverOnline"
      title="TopicServer 主题中心未连接（127.0.0.1:18086），请运行一键启动脚本或 ./build/topic_server 18086 mysql"
      type="warning"
      show-icon
      style="margin-bottom: 16px;"
    />
    <el-alert v-if="error" :title="error" type="error" show-icon style="margin-bottom: 16px;" />

    <div class="kpi-grid">
      <div class="kpi-card">
        <div class="kpi-label">TopicServer 状态</div>
        <div class="kpi-value" :style="{ color: serverOnline ? '#10b981' : '#ef4444' }">
          {{ serverOnline ? '在线运行' : '离线' }}
        </div>
        <div class="kpi-desc">基于主题服务端实时健康探针</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">活跃主题总数</div>
        <div class="kpi-value">{{ topics.length }}</div>
        <div class="kpi-desc">{{ topicSource.includes('mysql') ? '实时状态 + MySQL 持久化' : '主题服务内存快照' }}</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">在线订阅客户端</div>
        <div class="kpi-value">{{ clients.filter(c => c.online).length }} / {{ clients.length }}</div>
        <div class="kpi-desc">本机受控订阅节点集群</div>
      </div>
      <div class="kpi-card">
        <div class="kpi-label">当前活跃订阅关系</div>
        <div class="kpi-value">{{ totalSubscriptions }}</div>
        <div class="kpi-desc">多对多主题订阅映射总计</div>
      </div>
    </div>

    <!-- 全局主题列表 -->
    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">全局主题列表（实时同步自 TopicServer）</span>
          <span style="font-size: 12px; color: #64748b;">创建/发布直接走原生 TopicClient TCP 协议</span>
        </div>
      </template>
      <el-table :data="topics" stripe empty-text="当前暂无主题，点击右上角“+ 创建主题”即可创建">
        <el-table-column prop="topic" label="主题名称" min-width="150">
          <template #default="{ row }">
            <el-tag effect="dark" type="primary" class="mono">{{ row.topic }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="subscribers" label="订阅者数" width="96" />
        <el-table-column prop="messages" label="广播消息数" width="104" />
        <el-table-column prop="last_published" label="最近发布时间" min-width="165" class-name="mono">
          <template #default="{ row }">{{ row.last_published || '-' }}</template>
        </el-table-column>
        <el-table-column label="操作" width="175">
          <template #default="{ row }">
            <el-button size="small" type="success" plain @click="openPublish(row.topic)">发布</el-button>
            <el-button size="small" type="danger" plain @click="handleDeleteTopic(row.topic)">删除</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <!-- 多客户端同屏实时监控卡片 -->
    <div style="margin-bottom: 12px; display: flex; justify-content: space-between; align-items: center; flex-wrap: wrap; gap: 8px 18px;">
      <span style="font-size: 15px; font-weight: 600;">订阅客户端同屏实时监控面板（点击主题标签即可订阅 / 退订）</span>
      <span style="font-size: 12px; color: #64748b;">演示建议：让前两个客户端订阅同一主题、第三个不订阅，广播即可同屏对比</span>
    </div>

    <el-empty v-if="!clients.length" description="未检测到在线订阅客户端 (19001~19003)，请先运行 scripts/start_topic_clients.sh" />

    <el-row v-else :gutter="16" style="margin-bottom: 18px;">
      <el-col v-for="c in clients" :key="c.port" :xs="24" :md="12" :lg="8" style="margin-bottom: 12px;">
        <el-card shadow="never" class="client-card">
          <template #header>
            <div class="card-header-flex">
              <div>
                <b style="font-size: 15px;">{{ c.name }}</b>
                <span class="mono" style="font-size: 12px; color: #64748b; margin-left: 6px;">:{{ c.port }}</span>
              </div>
              <el-space>
                <el-tag :type="c.online ? 'success' : 'danger'" size="small">
                  {{ c.online ? '已连接' : '离线' }}
                </el-tag>
                <el-tag type="info" size="small">收 {{ c.messages }} 条</el-tag>
              </el-space>
            </div>
          </template>

          <div style="margin-bottom: 12px;">
            <div style="font-size: 12px; color: #64748b; margin-bottom: 6px;">快速订阅管理：</div>
            <div v-if="!topics.length" style="font-size: 12px; color: #94a3b8;">请先创建一个全局主题</div>
            <el-space v-else wrap>
              <el-check-tag
                v-for="t in topics"
                :key="t.topic"
                :checked="isSubscribed(c.port, t.topic)"
                @change="toggleSubscription(c, t.topic)"
              >
                {{ isSubscribed(c.port, t.topic) ? '✓ ' : '+ ' }}{{ t.topic }}
              </el-check-tag>
            </el-space>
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
                <el-tag size="small" type="warning" effect="light" class="mono">{{ m.topic }}</el-tag>
                <span class="mono">{{ m.time }}</span>
              </div>
              <div class="msg-body">{{ m.message }}</div>
            </div>
          </div>
        </el-card>
      </el-col>
    </el-row>

    <!-- 主题操作事件流 -->
    <el-card shadow="never" class="card-panel">
      <template #header>
        <span class="card-title">主题操作全局事件流</span>
      </template>
      <el-table :data="events" size="small" max-height="240" empty-text="暂无主题事件">
        <el-table-column prop="created_at" label="时间" width="180" class-name="mono" />
        <el-table-column prop="topic" label="主题" width="160" class-name="mono" />
        <el-table-column prop="type" label="动作" width="120">
          <template #default="{ row }">
            <el-tag size="small" :type="row.type === 'deleted' ? 'danger' : row.type === 'published' ? 'success' : 'primary'">
              {{ row.type }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="data" label="详情" min-width="200" />
      </el-table>
    </el-card>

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
        <el-button type="success" :loading="busy" @click="handlePublish">立即广播发送</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<style scoped>
.client-card {
  border-radius: 10px !important;
  border: 1px solid #e2e8f0 !important;
}
.msg-box-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 12px;
  color: #64748b;
  margin-bottom: 6px;
}
.msg-feed {
  background: #f8fafc;
  border: 1px solid #e2e8f0;
  border-radius: 8px;
  height: 200px;
  overflow-y: auto;
  padding: 8px;
}
.msg-empty {
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 12px;
  color: #94a3b8;
}
.msg-item {
  background: #ffffff;
  border: 1px solid #e2e8f0;
  border-radius: 6px;
  padding: 8px 10px;
  margin-bottom: 8px;
}
.msg-meta {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 11px;
  color: #94a3b8;
  margin-bottom: 4px;
}
.msg-body {
  font-size: 13px;
  color: #0f172a;
  word-break: break-word;
}
</style>
