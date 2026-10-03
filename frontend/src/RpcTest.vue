<script setup>
import { computed, ref, watch, onMounted } from 'vue'
const props = defineProps({ providers: { type: Array, required: true } })
const methods = computed(() => [...new Set(props.providers.filter(p => p.host === '127.0.0.1').map(p => p.method))])
const method = ref('')
const callType = ref('sync')
const schemas = ref([])
const records = ref([])
const params = ref('{}')
const busy = ref(false)
const output = ref(null)
const selected = computed(() => schemas.value.find(row => row.method === method.value))
function sample(type) {
  return ({ bool: false, integer: 0, number: 0, string: '', array: [], object: {} })[type]
}
watch([method, () => JSON.stringify(selected.value?.parameters)], () => {
  if (Array.isArray(selected.value?.parameters))
    params.value = JSON.stringify(Object.fromEntries(selected.value.parameters.map(p => [p.name, sample(p.type)])), null, 2)
  else params.value = '{}'
})
async function refresh() {
  try {
    const [list, history] = await Promise.all([fetch('/api/methods'), fetch('/api/rpc/history')])
    if (!list.ok || !history.ok) throw new Error('接口不可用')
    schemas.value = (await list.json()).methods || []
    records.value = (await history.json()).records || []
  } catch (e) { output.value = { ok: false, error: `读取描述或历史失败：${e.message}` } }
}
onMounted(refresh)
watch(() => props.providers, refresh)
async function call() {
  if (busy.value) return
  output.value = null
  let args
  try {
    args = JSON.parse(params.value)
    if (!args || typeof args !== 'object' || Array.isArray(args)) throw new Error('参数必须是 JSON 对象')
  } catch (e) { output.value = { ok: false, error: `参数格式错误：${e.message}` }; return }
  if (!method.value || !methods.value.includes(method.value)) {
    output.value = { ok: false, error: '请选择当前可发现的本机服务方法' }; return
  }
  busy.value = true
  try {
    const response = await fetch('/api/rpc/call', {
      method: 'POST', cache: 'no-store', signal: AbortSignal.timeout(5000),
      headers: { 'X-Service-Bus-Console': '1', 'Content-Type': 'application/json' },
      body: JSON.stringify({ method: method.value, params: args, callType: callType.value })
    })
    output.value = await response.json()
    await refresh()
  } catch (e) { output.value = { ok: false, error: `调用失败：${e.message}` } }
  finally { busy.value = false }
}
</script>
<template>
  <div class="heading"><div><div class="eyebrow">RPC TEST</div><h1>RPC 调用测试</h1><p>选择在线服务，按方法参数描述填写 JSON 并调用真实节点。</p></div></div>
  <section class="panel rpc-panel">
    <div class="panel-head"><div><h2>发起调用</h2><p>仅调用本机节点；请求超时 2 秒。历史只记录本页发起的调用。</p></div></div>
    <form @submit.prevent="call" class="rpc-form">
      <label>服务方法<select v-model="method" required><option value="" disabled>请选择在线方法</option><option v-for="name in methods" :key="name">{{ name }}</option></select></label>
      <label>调用方式<select v-model="callType"><option value="sync">同步</option><option value="future">Future 异步</option><option value="callback">回调</option></select></label>
      <p v-if="method">参数描述：{{ Array.isArray(selected?.parameters) ? selected.parameters.map(p => `${p.name}: ${p.type}`).join('，') || '无参数' : '不可用，请查阅服务端接口' }}</p>
      <label>JSON 参数<textarea v-model="params" spellcheck="false" rows="7" maxlength="2048"></textarea></label>
      <button type="submit" :disabled="busy || !methods.length">{{ busy ? '正在调用…' : '发起 RPC 调用' }}</button>
    </form>
    <div v-if="!methods.length" class="alert rpc-notice">当前没有可调用的本机节点，请先启动服务。</div>
  </section>
  <section v-if="output" class="panel rpc-panel" aria-live="polite"><div class="panel-head"><div><h2>调用结果</h2><p>{{ output.duration_ms === undefined ? '参数尚未发送' : `总耗时 ${output.duration_ms.toFixed(2)} ms` }}</p><p v-if="output.host">实际响应节点：<span class="mono">{{ output.host }}:{{ output.port }}</span></p></div><span class="pill" :class="output.ok ? 'online' : 'offline'">{{ output.ok ? '成功' : '失败' }}</span></div><pre>{{ JSON.stringify(output, null, 2) }}</pre></section>
  <section class="panel rpc-panel"><div class="panel-head"><div><h2>网页调用历史</h2><button @click="refresh">刷新</button></div></div><div class="table-wrap"><table><thead><tr><th>时间</th><th>方法</th><th>方式</th><th>耗时</th><th>状态</th></tr></thead><tbody><tr v-for="row in records" :key="row.id"><td>{{ row.created_at }}</td><td>{{ row.method }}</td><td>{{ row.callType }}</td><td>{{ row.duration_ms.toFixed(2) }} ms</td><td>{{ row.ok ? '成功' : row.error }}</td></tr><tr v-if="!records.length"><td colspan="5">暂无记录（未配置 MySQL 时不持久化）</td></tr></tbody></table></div></section>
</template>
