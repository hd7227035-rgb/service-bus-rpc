// 通用参数生成器：优先使用注册中心动态下发的 Schema，对常见演示方法填充更友好的示例值
const FRIENDLY_EXAMPLES = {
  add: { a: 12, b: 30 },
  multiply: { a: 6, b: 7 },
  subtract: { a: 100, b: 28 },
  max_value: { values: [12, 45, 7, 89, 23] },
  sum_array: { values: [10, 20, 30, 40] },
  average_array: { values: [88, 92, 95, 85] },
  count_items: { values: ['alpha', 'beta', 'gamma'] },
  join_text: { left: 'ServiceBus-', right: 'RPC' },
  reverse_text: { text: 'ServiceBus' },
  uppercase_text: { text: 'service_bus_rpc' },
  get_user_info: { user_id: 10086 },
  calc_order_price: { unit_price: 199.5, quantity: 3, vip_level: 2 },
  check_inventory: { sku: 'SKU-GPU-4090', quantity: 5 }
}

function defaultByType(type) {
  switch (type) {
    case 'bool': return true
    case 'integer': return 10
    case 'number': return 12.5
    case 'string': return 'demo_text'
    case 'array': return [10, 20, 30]
    case 'object': return { key: 'value' }
    default: return null
  }
}

export function buildParamsFromSchema(methodName, methodsList) {
  if (FRIENDLY_EXAMPLES[methodName]) {
    return JSON.stringify(FRIENDLY_EXAMPLES[methodName], null, 2)
  }
  const meta = (methodsList || []).find(m => m.method === methodName)
  if (Array.isArray(meta?.parameters) && meta.parameters.length > 0) {
    const obj = {}
    for (const p of meta.parameters) {
      obj[p.name] = defaultByType(p.type)
    }
    return JSON.stringify(obj, null, 2)
  }
  return '{}'
}

export function formatAgeMs(ageMs) {
  if (ageMs === undefined || ageMs === null || ageMs < 0) return '尚无样本'
  if (ageMs < 1000) return `${ageMs} ms 前`
  const sec = Math.floor(ageMs / 1000)
  if (sec < 60) return `${sec} 秒前`
  const min = Math.floor(sec / 60)
  if (min < 60) return `${min} 分 ${sec % 60} 秒前`
  const hr = Math.floor(min / 60)
  return `${hr} 小时 ${min % 60} 分前`
}
