<script setup>
import { computed, ref } from 'vue'
const props = defineProps({ providers: { type: Array, required: true } })
const methods = computed(() => [...new Set(props.providers.filter(p => p.host === '127.0.0.1').map(p => p.method))])
const method = ref('')
const params = ref('{"a":2,"b":3}')
const busy = ref(false)
const output = ref(null)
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
    const query = new URLSearchParams({ method: method.value, params: JSON.stringify(args) })
    if (query.toString().length > 4000) throw new Error('参数过长，请缩短后重试')
    const response = await fetch(`/api/rpc/call?${query}`, {
      cache: 'no-store', signal: AbortSignal.timeout(5000),
      headers: { 'X-Service-Bus-Console': '1' }
    })
    output.value = await response.json()
  } catch (e) { output.value = { ok: false, error: `调用失败：${e.message}` } }
  finally { busy.value = false }
}
</script>
<template>
  <div class="heading"><div><div class="eyebrow">RPC TEST</div><h1>RPC 调用测试</h1><p>选择实时发现的本机服务，填写 JSON 参数并发起一次真实 RPC 调用。</p></div></div>
  <section class="panel rpc-panel">
    <div class="panel-head"><div><h2>发起调用</h2><p>仅允许调用已注册的 127.0.0.1 节点；服务下线后无法调用。请求总超时 2 秒。</p></div></div>
    <form @submit.prevent="call" class="rpc-form">
      <label>服务方法<select v-model="method" required><option value="" disabled>请选择在线方法</option><option v-for="name in methods" :key="name">{{ name }}</option></select></label>
      <label>JSON 参数<textarea v-model="params" spellcheck="false" rows="7" maxlength="2048"></textarea></label>
      <button type="submit" :disabled="busy || !methods.length">{{ busy ? '正在调用…' : '发起 RPC 调用' }}</button>
    </form>
    <div v-if="!methods.length" class="alert rpc-notice">当前没有可调用的本机节点。请先启动并注册 add 服务。</div>
  </section>
  <section v-if="output" class="panel rpc-panel" aria-live="polite"><div class="panel-head"><div><h2>调用结果</h2><p>{{ output.duration_ms === undefined ? '参数尚未发送' : `总耗时 ${output.duration_ms.toFixed(2)} ms` }}</p></div><span class="pill" :class="output.ok ? 'online' : 'offline'">{{ output.ok ? '成功' : '失败' }}</span></div><pre>{{ JSON.stringify(output, null, 2) }}</pre></section>
</template>
