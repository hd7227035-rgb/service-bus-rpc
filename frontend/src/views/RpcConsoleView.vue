<script setup>
import { computed, onMounted, ref, watch } from 'vue'
import { api } from '../api'
import { buildParamsFromSchema } from '../utils/params'
import EChartBox from '../components/EChartBox.vue'

const methods = ref([])
const records = ref([])
const historySource = ref('not_configured')

const method = ref('')
const callType = ref('sync')
const routing = ref('adaptive')
const count = ref(1)
const paramsText = ref('{}')
const busy = ref(false)
const output = ref(null)
const error = ref('')

const selectedMeta = computed(() => methods.value.find(m => m.method === method.value))

function fillPreset(name) {
  paramsText.value = buildParamsFromSchema(name, methods.value)
}

watch(method, (val) => {
  if (val) fillPreset(val)
})

async function refresh() {
  try {
    const [m, h] = await Promise.all([api.getMethods(), api.getRpcHistory()])
    methods.value = m.methods || []
    records.value = h.records || []
    historySource.value = h.source || 'not_configured'
    if (!method.value && methods.value.length > 0) {
      const preferred = methods.value.find(x => x.method === 'calc_order_price') || methods.value[0]
      method.value = preferred.method
    }
    error.value = ''
  } catch (e) {
    error.value = e.message
  }
}

onMounted(refresh)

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
    output.value = { ok: false, error: `参数格式错误：${e.message}` }
    return
  }
  if (!method.value) {
    output.value = { ok: false, error: '请选择一个在线服务方法' }
    return
  }
  busy.value = true
  try {
    output.value = await api.callRpc({
      method: method.value,
      params: args,
      callType: callType.value,
      routing: routing.value,
      count: Number(count.value)
    })
    await refresh()
  } catch (e) {
    output.value = e.data || { ok: false, error: e.message }
  } finally {
    busy.value = false
  }
}

const distributionOption = computed(() => {
  if (!output.value?.distribution) return null
  const entries = Object.entries(output.value.distribution).sort((a, b) => a[0].localeCompare(b[0]))
  if (!entries.length) return null
  const total = entries.reduce((sum, [, v]) => sum + v, 0) || 1
  return {
    tooltip: { trigger: 'axis', axisPointer: { type: 'shadow' } },
    grid: { left: 68, right: 98, top: 14, bottom: 20 },
    xAxis: {
      type: 'value',
      splitNumber: 3,
      splitLine: { lineStyle: { type: 'dashed', color: '#e2e8f0' } }
    },
    yAxis: {
      type: 'category',
      data: entries.map(([k]) => `:${k.split(':').pop()}`),
      axisLine: { lineStyle: { color: '#cbd5e1' } }
    },
    series: [
      {
        type: 'bar',
        barMaxWidth: 24,
        itemStyle: { color: '#2563eb', borderRadius: [0, 5, 5, 0] },
        label: {
          show: true,
          position: 'right',
          formatter: (p) => `${p.value} 次 (${((p.value / total) * 100).toFixed(0)}%)`,
          color: '#334155',
          fontSize: 11
        },
        data: entries.map(([, v]) => v)
      }
    ]
  }
})
</script>

<template>
  <div>
    <div class="page-header">
      <div>
        <h1 class="page-title">RPC 远程调用调试台</h1>
        <p class="page-subtitle">自动读取注册中心方法 Schema，支持三种调用范式（Sync / Future / Callback）及四种选路策略</p>
      </div>
      <el-button @click="refresh">刷新服务列表</el-button>
    </div>

    <el-alert v-if="error" :title="error" type="error" show-icon style="margin-bottom: 16px;" />

    <el-row :gutter="16">
      <el-col :xs="24" :lg="11">
        <el-card shadow="never" class="card-panel">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">构造 RPC 请求</span>
              <el-button v-if="method" size="small" link type="primary" @click="fillPreset(method)">按 Schema 生成参数</el-button>
            </div>
          </template>

          <el-form label-position="top" @submit.prevent="invoke">
            <el-form-item label="在线服务方法（动态发现，零硬编码）">
              <el-select v-model="method" placeholder="请选择服务方法" style="width: 100%;" filterable>
                <el-option v-for="m in methods" :key="m.method" :label="m.method" :value="m.method" />
              </el-select>
            </el-form-item>

            <div v-if="selectedMeta?.parameters?.length" style="margin-bottom: 14px;">
              <div style="font-size: 12px; color: #64748b; margin-bottom: 6px;">参数契约 Schema：</div>
              <el-space wrap>
                <el-tag v-for="p in selectedMeta.parameters" :key="p.name" size="small" type="info">
                  {{ p.name }}: {{ p.type }}
                </el-tag>
              </el-space>
            </div>

            <el-row :gutter="12">
              <el-col :span="12">
                <el-form-item label="调用方式">
                  <el-select v-model="callType" style="width: 100%;">
                    <el-option label="同步阻塞 (Sync)" value="sync" />
                    <el-option label="Future 异步" value="future" />
                    <el-option label="回调驱动 (Callback)" value="callback" />
                  </el-select>
                </el-form-item>
              </el-col>
              <el-col :span="12">
                <el-form-item label="连续调用次数 (1~100)">
                  <el-input-number v-model="count" :min="1" :max="100" style="width: 100%;" />
                </el-form-item>
              </el-col>
            </el-row>

            <el-form-item label="客户端负载均衡 / 选路策略">
              <el-radio-group v-model="routing" size="small">
                <el-radio-button value="round_robin">轮询</el-radio-button>
                <el-radio-button value="random">随机</el-radio-button>
                <el-radio-button value="least_used">最少调用</el-radio-button>
                <el-radio-button value="adaptive">★ 自适应反馈</el-radio-button>
              </el-radio-group>
            </el-form-item>

            <el-form-item label="请求参数 (JSON)">
              <el-input v-model="paramsText" type="textarea" :rows="6" class="mono" spellcheck="false" />
            </el-form-item>

            <el-button type="primary" native-type="submit" :loading="busy" :disabled="!methods.length" style="width: 100%;">
              {{ busy ? '正在调用远端节点...' : '发起 RPC 远程调用' }}
            </el-button>
          </el-form>
        </el-card>
      </el-col>

      <el-col :xs="24" :lg="13">
        <el-card shadow="never" class="card-panel" style="min-height: 468px;">
          <template #header>
            <div class="card-header-flex">
              <span class="card-title">调用响应结果</span>
              <el-tag v-if="output" :type="output.ok ? 'success' : 'danger'">
                {{ output.ok ? '调用成功' : '调用失败' }}
              </el-tag>
            </div>
          </template>

          <el-empty v-if="!output" description="选择方法并点击“发起 RPC 远程调用”查看真实返回结果" />

          <template v-else>
            <el-descriptions :column="3" border size="small" style="margin-bottom: 14px;">
              <el-descriptions-item v-if="!output.calls" label="响应节点">
                <span class="mono">{{ output.host ? `${output.host}:${output.port}` : '未选定' }}</span>
              </el-descriptions-item>
              <el-descriptions-item v-if="!output.calls" label="耗时">
                {{ output.duration_ms !== undefined ? `${Number(output.duration_ms).toFixed(2)} ms` : '-' }}
              </el-descriptions-item>
              <el-descriptions-item v-if="!output.calls" label="选路策略">
                {{ output.routing || routing }}
              </el-descriptions-item>
              <el-descriptions-item v-if="output.calls" label="总次数">{{ output.count }}</el-descriptions-item>
              <el-descriptions-item v-if="output.calls" label="成功次数">{{ output.succeeded }}</el-descriptions-item>
              <el-descriptions-item v-if="output.calls" label="策略">{{ routing }}</el-descriptions-item>
            </el-descriptions>

            <div v-if="distributionOption" style="margin-bottom: 14px;">
              <div style="font-size: 13px; font-weight: 600; margin-bottom: 6px;">负载均衡节点流量分布</div>
              <EChartBox :option="distributionOption" height="190px" />
            </div>

            <div v-if="output.calls" style="margin-bottom: 12px;">
              <el-table :data="output.calls" size="small" max-height="180">
                <el-table-column type="index" label="#" width="50" />
                <el-table-column label="响应节点" min-width="140" class-name="mono">
                  <template #default="{ row }">{{ row.host ? `${row.host}:${row.port}` : '未选定' }}</template>
                </el-table-column>
                <el-table-column label="状态" width="84">
                  <template #default="{ row }">
                    <el-tag :type="row.ok ? 'success' : 'danger'" size="small">{{ row.ok ? '成功' : '失败' }}</el-tag>
                  </template>
                </el-table-column>
                <el-table-column label="耗时 (ms)" width="96">
                  <template #default="{ row }">{{ Number(row.duration_ms).toFixed(2) }}</template>
                </el-table-column>
              </el-table>
            </div>

            <div style="font-size: 12px; color: #64748b; margin-bottom: 4px;">JSON 报文详情：</div>
            <pre class="json-pre mono">{{ JSON.stringify(output.calls ? { ok: output.ok, succeeded: output.succeeded, distribution: output.distribution } : output, null, 2) }}</pre>
          </template>
        </el-card>
      </el-col>
    </el-row>

    <el-card shadow="never" class="card-panel">
      <template #header>
        <div class="card-header-flex">
          <span class="card-title">网页调用历史记录</span>
          <el-tag size="small" type="info">{{ historySource === 'not_configured' ? '内存模式（不持久）' : 'MySQL rpc_call_records 表' }}</el-tag>
        </div>
      </template>
      <el-table :data="records" size="small" max-height="280" empty-text="暂无网页调用历史">
        <el-table-column prop="created_at" label="调用时间" width="185" class-name="mono" />
        <el-table-column prop="method" label="方法" width="150" class-name="mono" />
        <el-table-column prop="callType" label="方式" width="85" />
        <el-table-column label="响应节点" width="150" class-name="mono">
          <template #default="{ row }">{{ row.host ? `${row.host}:${row.port}` : '未选定' }}</template>
        </el-table-column>
        <el-table-column label="耗时 (ms)" width="96">
          <template #default="{ row }">{{ Number(row.duration_ms).toFixed(2) }}</template>
        </el-table-column>
        <el-table-column label="结果状态" min-width="120">
          <template #default="{ row }">
            <el-tag :type="row.ok ? 'success' : 'danger'" size="small">{{ row.ok ? '成功' : (row.error || '失败') }}</el-tag>
          </template>
        </el-table-column>
      </el-table>
    </el-card>
  </div>
</template>

<style scoped>
.json-pre {
  background: #0f172a;
  color: #e2e8f0;
  padding: 12px 14px;
  border-radius: 8px;
  font-size: 12px;
  max-height: 200px;
  overflow: auto;
  margin: 0;
}
</style>
