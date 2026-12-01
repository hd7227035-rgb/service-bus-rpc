<script setup>
import { onMounted, onUnmounted, ref, watch } from 'vue'
import * as echarts from 'echarts'

const props = defineProps({
  option: { type: Object, required: true },
  height: { type: String, default: '320px' }
})

const container = ref(null)
let chart = null
let observer = null

function renderChart() {
  if (!chart) return
  chart.setOption(props.option, { notMerge: true })
}

function getDataURL(opts = {}) {
  if (!chart) return ''
  return chart.getDataURL({
    type: 'png',
    pixelRatio: 2,
    backgroundColor: '#ffffff',
    ...opts
  })
}

defineExpose({ getDataURL })

onMounted(() => {
  if (!container.value) return
  chart = echarts.init(container.value)
  renderChart()
  observer = new ResizeObserver(() => {
    chart?.resize()
  })
  observer.observe(container.value)
})

watch(() => props.option, renderChart, { deep: true })

onUnmounted(() => {
  observer?.disconnect()
  chart?.dispose()
  chart = null
})
</script>

<template>
  <div ref="container" :style="{ width: '100%', height }"></div>
</template>
