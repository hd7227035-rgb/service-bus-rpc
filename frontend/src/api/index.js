const CONSOLE_HEADERS = {
  'Content-Type': 'application/json',
  'X-Service-Bus-Console': '1'
}

async function request(url, options = {}) {
  const controller = new AbortController()
  const timeoutMs = options.timeoutMs ?? 8000
  const timer = setTimeout(() => controller.abort(), timeoutMs)
  try {
    const res = await fetch(url, {
      cache: 'no-store',
      signal: controller.signal,
      ...options
    })
    const text = await res.text()
    let data = {}
    if (text) {
      try {
        data = JSON.parse(text)
      } catch {
        data = { raw: text }
      }
    }
    if (!res.ok) {
      const err = new Error(data.error || `请求失败 (HTTP ${res.status})`)
      err.status = res.status
      err.data = data
      throw err
    }
    return data
  } catch (e) {
    if (e.name === 'AbortError') {
      throw new Error('请求超时，请检查注册中心服务是否在线')
    }
    throw e
  } finally {
    clearTimeout(timer)
  }
}

export function getJson(url, timeoutMs) {
  return request(url, { method: 'GET', timeoutMs })
}

export function postJson(url, body = {}, timeoutMs = 10000) {
  return request(url, {
    method: 'POST',
    headers: CONSOLE_HEADERS,
    body: JSON.stringify(body),
    timeoutMs
  })
}

export const api = {
  // 总览
  getOverview: () => getJson('/api/overview'),

  // 服务注册与发现
  getDiscovery: () => getJson('/api/discovery'),
  getServices: () => getJson('/api/services'),
  getHealth: () => getJson('/api/health'),
  getEvents: () => getJson('/api/events'),

  // RPC 调用与方法契约
  getMethods: () => getJson('/api/methods'),
  getRpcHistory: () => getJson('/api/rpc/history'),
  callRpc: (payload) => postJson('/api/rpc/call', payload, 15000),

  // 主题发布订阅（服务端全局 + 客户端对等控制）
  getTopics: () => getJson('/api/topics'),
  getTopicEvents: () => getJson('/api/topic-events'),
  getTopicMessages: (topic) => getJson(`/api/topics/${encodeURIComponent(topic)}/messages`),
  createTopic: (topic) => postJson('/api/topics/create', { topic }),
  deleteTopic: (topic) => postJson('/api/topics/delete', { topic }),
  publishTopic: (topic, message, noLocal = true) => postJson('/api/topics/publish', { topic, message, no_local: Boolean(noLocal) }),

  getTopicClients: () => getJson('/api/topic-clients'),
  getClientSubscriptions: (port) => getJson(`/api/topic-clients/${port}/subscriptions`),
  getClientMessages: (port) => getJson(`/api/topic-clients/${port}/messages`),
  createTopicByClient: (port, topic) => postJson(`/api/topic-clients/${port}/create-topic`, { topic }),
  publishTopicByClient: (port, topic, message, noLocal = true) => postJson(`/api/topic-clients/${port}/publish`, { topic, message, no_local: Boolean(noLocal) }),
  deleteTopicByClient: (port, topic) => postJson(`/api/topic-clients/${port}/delete-topic`, { topic }),
  subscribeClient: (port, topic) => postJson(`/api/topic-clients/${port}/subscribe`, { topic }),
  unsubscribeClient: (port, topic) => postJson(`/api/topic-clients/${port}/unsubscribe`, { topic }),
  clearClientMessages: (port) => postJson(`/api/topic-clients/${port}/clear-messages`, {}),

  // 高并发压测与自适应选路实验（支持多服务调用端视角）
  getConsumers: () => getJson('/api/consumers'),
  startBenchmark: (payload) => postJson('/api/benchmark/start', payload),
  stopBenchmark: () => postJson('/api/benchmark/stop', {}),
  getBenchmarkStatus: () => getJson('/api/benchmark/status'),
  getBenchmarkHistory: () => getJson('/api/benchmark/history'),
  getRoutingFeedback: () => getJson('/api/routing/feedback'),
  resetRouting: (clientId = '') => postJson('/api/routing/reset', clientId ? { clientId } : {}),

  // 动态节点扩缩容与故障注入
  getNodes: () => getJson('/api/nodes'),
  startNode: (port) => postJson(`/api/nodes/${port}/start`, {}, 15000),
  stopNode: (port) => postJson(`/api/nodes/${port}/stop`, {}, 10000),
  getFaultNodes: () => getJson('/api/fault-nodes'),
  setFaultNode: (port, payload) => postJson(`/api/fault-nodes/${port}`, payload)
}
