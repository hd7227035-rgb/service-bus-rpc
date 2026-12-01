<script setup>
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { api } from '../api'
import { buildParamsFromSchema } from '../utils/params'
import EChartBox from '../components/EChartBox.vue'

const methods = ref([])
const consumers = ref([
  { id: 'gateway-console', label: '控制台调用端', total_calls: 0 },
  { id: 'order-consumer', label: '订单业务调用端', total_calls: 0 },
  { id: 'bench-runner', label: '压测引擎调用端', total_calls: 0 }
])
const records = ref([])
const historySource = ref('not_configured')

const clientId = ref('gateway-console')
const method = ref('')
const callType = ref('sync')
const routing = ref('adaptive')
const count = ref(1)
const paramsText = ref('{}')
const busy = ref(false)
const output = ref(null)
const error = ref('')

const selectedMeta = computed(() => methods.value.find(m => m.method === method.value))
const activeConsumerLabel = computed(() => {
  const id = output.value?.clientId || clientId.value
  return consumers.value.find(c => c.id === id)?.label || id
})
const isBatchPartialFail = computed(() =>
  Boolean(output.value && !output.value.ok && output.value.calls && Number(output.value.succeeded || 0) > 0)
)
const isParamError = computed(() => {
  if (!output.value || output.value.ok) return false
  if (output.value.localSyntaxError || output.value.all_invalid_params) return true
  const err = String(output.value.error || '')
  return err.includes('RCODE_INVALID_PARAMS') || err.includes('参数校验失败') || err.includes('参数格式错误') || err.includes('invalid method, parameters')
})

function fillPreset(name) {
  paramsText.value = buildParamsFromSchema(name, methods.value)
}

watch(method, (val) => {
  if (val) fillPreset(val)
})

async function refresh() {
  try {
    const [m, h, c] = await Promise.all([
      api.getMethods(),
      api.getRpcHistory(),
      api.getConsumers().catch(() => ({ consumers: [] }))
    ])
    methods.value = m.methods || []
    records.value = h.records || []
    historySource.value = h.source || 'not_configured'
    if (Array.isArray(c.consumers) && c.consumers.length) {
      consumers.value = c.consumers
    }
    if (!method.value && methods.value.length > 0) {
      const preferred = methods.value.find(x => x.method === 'calc_order_price') || methods.value[0]
      method.value = preferred.method
    }
    error.value = ''
  } catch (e) {
    error.value = e.message
  }
}

onMounted(() => {
  refresh()
  window.addEventListener('servicebus:refresh', refresh)
})

onUnmounted(() => {
  window.removeEventListener('servicebus:refresh', refresh)
})

async function invoke() {
  if (busy.value) return
  output.value = null
  let args
  try {
    args = JSON.parse(paramsText.value)
    if (!args || typeof args !== 'object' || Array.isArray(args)) {
      throw new Error('JSON 参数顶层必须是对象 {}')
    }
  } catch (e) {
    output.value = {
      ok: false,
      clientId: clientId.value,
      routing: routing.value,
      localSyntaxError: true,
      error: `本地 JSON 语法有误（未向服务端发起远程 RPC 请求）：${e.message}`
    }
    return
  }
  if (!method.value) {
    output.value = { ok: false, error: '请选择一个在线服务方法' }
    return
  }
  busy.value = true
  try {
    output.value = await api.callRpc({
      clientId: clientId.value,
      method: method.value,
      params: args,
      callType: callType.value,
      routing: routing.value,
      count: Number(count.value)
    })
  } catch (e) {
    output.value = e.data || { ok: false, clientId: clientId.value, routing: routing.value, error: e.message }
  } finally {
    await refresh()
    busy.value = false
  }
}

const distributionOption = computed(() => {
  if (!output.value?.distribution) return null
  const entries = Object.entries(output.value.distribution).sort((a, b) => a[0].localeCompare(b[0]))
  if (!entries.length) return null
  const total = entries.reduce((sum, [, v]) => sum + v, 0) || 1
  return {
    backgroundColor: '#ffffff',
    tooltip: { trigger: 'axis', axisPointer: { type: 'shadow' } },
    grid: { left: 64, right: 98, top: 12, bottom: 20 },
    xAxis: {
      type: 'value',
      splitNumber: 3,
      axisLabel: { color: '#5a5f66', fontSize: 12 },
      splitLine: { lineStyle: { type: 'dashed', color: '#e8ecf2' } }
    },
    yAxis: {
      type: 'category',
      data: entries.map(([k]) => `:${k.split(':').pop()}`),
      axisLabel: { color: '#1a1c1e', fontSize: 12 },
      axisLine: { lineStyle: { color: '#c2cad6' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 22,
        itemStyle: { color: '#0b57d0', borderRadius: [0, 4, 4, 0] },
        label: {
          show: true,
          position: 'right',
          formatter: (p) => `${p.value} 次 (${((p.value / total) * 100).toFixed(0)}%)`,
          color: '#444746',
          fontSize: 12
        },
        data: entries.map(([, v]) => v)
      }
    ]
  }
})
</script>

<template>
  <div class="page-container">
    <header class="page-header">
      <div>
        <h1 class="page-title">RPC 调用调试台</h1>
        <p class="page-subtitle">支持多服务调用端独立选路调用、自动读取方法 Schema、Sync / Future / Callback 三范式与负载均衡分布观察。</p>
      </div>
      <div class="page-actions">
        <el-button @click="refresh">刷新服务列表</el-button>
      </div>
    </header>

    <el-alert v-if="error" :title="error" type="error" show-icon />

    <div class="rpc-grid">
      <!-- 请求构造面板 -->
      <section class="panel" aria-labelledby="rpc-req-heading">
        <div class="panel-header">
          <div>
            <h2 id="rpc-req-heading" class="panel-title">构造 RPC 请求</h2>
            <p class="panel-sub">多服务调用端独立连接池 · 零硬编码动态服务发现</p>
          </div>
          <el-button v-if="method" size="small" link type="primary" @click="fillPreset(method)">
            按 Schema 生成参数
          </el-button>
        </div>

        <div class="panel-body">
          <el-form label-position="top" @submit.prevent="invoke">
            <el-form-item label="发起调用的服务调用端（多对多独立客户端实例）">
              <el-select v-model="clientId" style="width: 100%;">
                <el-option
                  v-for="c in consumers"
                  :key="c.id"
                  :label="`${c.label} (${c.id}) · 累计 ${c.total_calls || 0} 次`"
                  :value="c.id"
                />
              </el-select>
            </el-form-item>

            <el-form-item label="在线服务方法（动态发现）">
              <el-select v-model="method" placeholder="请选择服务方法" style="width: 100%;" filterable>
                <el-option v-for="m in methods" :key="m.method" :label="m.method" :value="m.method" />
              </el-select>
            </el-form-item>

            <div v-if="selectedMeta?.parameters?.length" class="schema-box">
              <div class="schema-label">参数契约 Schema：</div>
              <div class="schema-pills">
                <span v-for="p in selectedMeta.parameters" :key="p.name" class="schema-pill mono">
                  {{ p.name }}: {{ p.type }}
                </span>
              </div>
            </div>

            <div class="form-two-col">
              <el-form-item label="调用方式">
                <el-select v-model="callType" style="width: 100%;">
                  <el-option label="同步阻塞 (Sync)" value="sync" />
                  <el-option label="Future 异步" value="future" />
                  <el-option label="回调驱动 (Callback)" value="callback" />
                </el-select>
              </el-form-item>
              <el-form-item label="连续调用次数 (1~100)">
                <el-input-number v-model="count" :min="1" :max="100" style="width: 100%;" />
              </el-form-item>
            </div>

            <el-form-item label="客户端负载均衡 / 选路策略">
              <el-radio-group v-model="routing" size="small">
                <el-radio-button value="round_robin">轮询</el-radio-button>
                <el-radio-button value="random">随机</el-radio-button>
                <el-radio-button value="least_used">最少调用</el-radio-button>
                <el-radio-button value="adaptive">★ 自适应反馈</el-radio-button>
              </el-radio-group>
            </el-form-item>

            <el-form-item label="请求参数 (JSON)">
              <el-input v-model="paramsText" type="textarea" :rows="5" class="mono" spellcheck="false" />
            </el-form-item>

            <el-button
              type="primary"
              native-type="submit"
              :loading="busy"
              :disabled="!methods.length"
              style="width: 100%;"
            >
              {{ busy ? '正在调用远端节点...' : '发起 RPC 远程调用' }}
            </el-button>
          </el-form>
        </div>
      </section>

      <!-- 响应结果面板 -->
      <section class="panel result-panel" aria-labelledby="rpc-res-heading">
        <div class="panel-header">
          <div>
            <h2 id="rpc-res-heading" class="panel-title">调用响应结果</h2>
            <p class="panel-sub">展示发起端、响应节点、端到端耗时及流量分发详情</p>
          </div>
          <span
            v-if="output"
            class="status-pill"
            :class="output.ok ? 'pill-ok' : isBatchPartialFail ? 'pill-warn' : 'pill-err'"
          >
            {{ output.ok ? '● 调用成功' : isBatchPartialFail ? `▲ 部分节点异常 (${output.succeeded}/${output.count})` : '✕ 调用失败' }}
          </span>
        </div>

        <div class="panel-body">
          <el-empty v-if="!output" description="选择服务调用端与方法并点击「发起 RPC 远程调用」查看真实返回结果" />

          <template v-else>
            <el-alert
              v-if="!output.ok"
              :title="output.error || 'RPC 调用失败'"
              :type="isBatchPartialFail && !isParamError ? 'warning' : 'error'"
              show-icon
              :closable="false"
              style="margin-block-end: 0.875rem;"
            >
              <template #default>
                <div v-if="isParamError && method" style="display: flex; align-items: center; gap: 0.5rem; margin-top: 0.25rem; flex-wrap: wrap;">
                  <span>请对照左侧参数契约检查 JSON 字段名、引号与数据类型</span>
                  <el-button size="small" type="primary" link @click="fillPreset(method)">恢复示例参数</el-button>
                </div>
                <div v-else style="margin-top: 0.25rem;">
                  <span>请求参数有效，异常来自服务提供端（故障注入、节点下线或请求超时），可查看下方单次明细或节点健康状态。</span>
                </div>
              </template>
            </el-alert>
            <!-- 四格摘要指标带 -->
            <div class="res-strip" aria-label="调用响应摘要">
              <div class="res-cell">
                <span class="res-label">发起调用端</span>
                <span class="res-value" :title="activeConsumerLabel">{{ activeConsumerLabel }}</span>
              </div>
              <div class="res-cell">
                <span class="res-label">{{ output.calls ? '总调用次数' : '响应服务提供端' }}</span>
                <span class="res-value mono tabular">
                  {{ output.calls ? output.count : (output.host ? `${output.host}:${output.port}` : '未选定') }}
                </span>
              </div>
              <div class="res-cell">
                <span class="res-label">{{ output.calls ? '成功次数' : '耗时' }}</span>
                <span class="res-value tabular">
                  {{ output.calls
                    ? `${output.succeeded} / ${output.count}`
                    : (output.duration_ms !== undefined ? `${Number(output.duration_ms).toFixed(2)} ms` : '-') }}
                </span>
              </div>
              <div class="res-cell">
                <span class="res-label">选路策略</span>
                <span class="res-value mono">{{ output.routing || routing }}</span>
              </div>
            </div>

            <div v-if="distributionOption" class="dist-section">
              <div class="sub-block-title">负载均衡节点流量分布</div>
              <EChartBox :option="distributionOption" height="185px" />
            </div>

            <div v-if="output.calls" class="calls-table-wrap">
              <el-table :data="output.calls" size="small" max-height="180">
                <el-table-column type="index" label="#" width="50" class-name="tabular" />
                <el-table-column label="响应节点" min-width="140" class-name="mono tabular">
                  <template #default="{ row }">{{ row.host ? `${row.host}:${row.port}` : '未选定' }}</template>
                </el-table-column>
                <el-table-column label="状态" width="96">
                  <template #default="{ row }">
                    <span class="status-pill" :class="row.ok ? 'pill-ok' : 'pill-err'" :title="row.error || ''">
                      {{ row.ok ? '● 成功' : '✕ 失败' }}
                    </span>
                  </template>
                </el-table-column>
                <el-table-column label="耗时 (ms)" width="100" class-name="tabular">
                  <template #default="{ row }">{{ Number(row.duration_ms).toFixed(2) }}</template>
                </el-table-column>
              </el-table>
            </div>

            <div class="sub-block-title">JSON 报文详情</div>
            <pre class="json-pre mono">{{ JSON.stringify(output.calls ? { ok: output.ok, clientId: output.clientId, succeeded: output.succeeded, distribution: output.distribution } : output, null, 2) }}</pre>
          </template>
        </div>
      </section>
    </div>

    <!-- 调用历史记录 -->
    <section class="panel" aria-labelledby="rpc-history-heading">
      <div class="panel-header">
        <h2 id="rpc-history-heading" class="panel-title">网页调用历史记录</h2>
        <span class="sync-pill">{{ historySource === 'not_configured' ? '内存模式（不持久）' : 'MySQL rpc_call_records 表' }}</span>
      </div>
      <el-table :data="records" size="small" max-height="280" empty-text="暂无网页调用历史">
        <el-table-column prop="created_at" label="调用时间" width="182" class-name="mono tabular" />
        <el-table-column prop="method" label="方法" width="160" class-name="mono" />
        <el-table-column prop="callType" label="方式" width="88" />
        <el-table-column label="响应节点" width="150" class-name="mono tabular">
          <template #default="{ row }">{{ row.host ? `${row.host}:${row.port}` : '未选定' }}</template>
        </el-table-column>
        <el-table-column label="耗时 (ms)" width="100" class-name="tabular">
          <template #default="{ row }">{{ Number(row.duration_ms).toFixed(2) }}</template>
        </el-table-column>
        <el-table-column label="结果状态" min-width="130">
          <template #default="{ row }">
            <span class="status-pill" :class="row.ok ? 'pill-ok' : 'pill-err'">
              {{ row.ok ? '● 成功' : `✕ ${row.error || '失败'}` }}
            </span>
          </template>
        </el-table-column>
      </el-table>
    </section>
  </div>
</template>

<style scoped>
.rpc-grid {
  display: grid;
  grid-template-columns: minmax(0, 11fr) minmax(0, 13fr);
  gap: 1.25rem;
  align-items: start;
}

.result-panel {
  min-block-size: 31rem;
}

.schema-box {
  margin-block-end: 1rem;
}

.schema-label {
  font-size: 0.8125rem;
  color: var(--text-muted);
  margin-block-end: 0.375rem;
}

.schema-pills {
  display: flex;
  flex-wrap: wrap;
  gap: 0.375rem;
}

.schema-pill {
  font-size: 0.8125rem;
  color: var(--text-secondary);
  background: var(--bg-subtle);
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-sm);
  padding: 0.125rem 0.5rem;
}

.form-two-col {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 0.75rem;
}

.res-strip {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  background: var(--bg-subtle);
  overflow: hidden;
  margin-block-end: 1rem;
}

.res-cell {
  padding: 0.625rem 0.75rem;
  display: flex;
  flex-direction: column;
  gap: 0.125rem;
  min-inline-size: 0;
}

.res-cell + .res-cell {
  border-inline-start: 1px solid var(--border-hairline);
}

.res-label {
  font-size: 0.8125rem;
  color: var(--text-muted);
}

.res-value {
  font-size: 0.90625rem;
  font-weight: 600;
  color: var(--text-primary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.dist-section {
  margin-block-end: 1rem;
}

.calls-table-wrap {
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-md);
  overflow: hidden;
  margin-block-end: 1rem;
}

.sub-block-title {
  font-size: 0.84375rem;
  font-weight: 600;
  color: var(--text-secondary);
  margin-block-end: 0.375rem;
}

.json-pre {
  background: var(--bg-subtle);
  color: var(--text-primary);
  border: 1px solid var(--border-hairline);
  padding: 0.75rem 0.875rem;
  border-radius: var(--radius-md);
  font-size: 0.8125rem;
  line-height: 1.55;
  max-block-size: 13.5rem;
  overflow: auto;
  margin: 0;
}

@media (max-width: 1080px) {
  .rpc-grid {
    grid-template-columns: 1fr;
  }
}

@media (max-width: 720px) {
  .res-strip {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
  .res-cell:nth-child(3) {
    border-inline-start: none;
  }
  .res-cell:nth-child(n + 3) {
    border-block-start: 1px solid var(--border-hairline);
  }
}

@media (max-width: 540px) {
  .form-two-col {
    grid-template-columns: 1fr;
  }
}
</style>
