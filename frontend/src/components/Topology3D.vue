<script setup>
import { onMounted, onUnmounted, ref, watch } from 'vue'
import * as THREE from 'three'
import { OrbitControls } from 'three/examples/jsm/controls/OrbitControls.js'

const props = defineProps({
  nodes: { type: Array, default: () => [] },
  topicServer: { type: Object, default: () => ({ online: false, topic_count: 0 }) },
  topicClients: { type: Array, default: () => [] },
  showStandby: { type: Boolean, default: true }
})

const mountEl = ref(null)
const autoRotate = ref(true)

let renderer = null
let scene = null
let camera = null
let controls = null
let graphGroup = null
let animId = null
let resizeObserver = null
let particles = []

function makeLabelSprite(title, subtitle, accentColor, dimmed = false) {
  const canvas = document.createElement('canvas')
  const dpr = 2
  const w = 260
  const h = 76
  canvas.width = w * dpr
  canvas.height = h * dpr
  const ctx = canvas.getContext('2d')
  ctx.scale(dpr, dpr)

  // 圆角卡片背景（白底科研风，高对比度）
  const r = 10
  ctx.fillStyle = dimmed ? 'rgba(248, 250, 252, 0.82)' : 'rgba(255, 255, 255, 0.96)'
  ctx.strokeStyle = accentColor
  ctx.lineWidth = dimmed ? 1.5 : 2.5
  ctx.beginPath()
  ctx.roundRect(4, 4, w - 8, h - 8, r)
  ctx.fill()
  ctx.stroke()

  // 左侧色条
  ctx.fillStyle = accentColor
  ctx.beginPath()
  ctx.roundRect(4, 4, 7, h - 8, [r, 0, 0, r])
  ctx.fill()

  ctx.fillStyle = dimmed ? '#64748b' : '#0f172a'
  ctx.font = 'bold 16px "PingFang SC", "Microsoft YaHei", sans-serif'
  ctx.fillText(title, 20, 32)

  ctx.fillStyle = '#475569'
  ctx.font = '13px ui-monospace, Menlo, Consolas, monospace'
  ctx.fillText(subtitle, 20, 56)

  const tex = new THREE.CanvasTexture(canvas)
  tex.needsUpdate = true
  const mat = new THREE.SpriteMaterial({ map: tex, transparent: true, depthTest: false })
  const sprite = new THREE.Sprite(mat)
  sprite.scale.set(4.3, 1.26, 1)
  return sprite
}

function addNodeMesh(pos, colorHex, radius, title, subtitle, dimmed = false) {
  const geo = new THREE.SphereGeometry(radius, 32, 32)
  const mat = new THREE.MeshStandardMaterial({
    color: colorHex,
    roughness: 0.25,
    metalness: 0.15,
    transparent: dimmed,
    opacity: dimmed ? 0.38 : 0.96
  })
  const mesh = new THREE.Mesh(geo, mat)
  mesh.position.copy(pos)
  graphGroup.add(mesh)

  // 外圈光环
  if (!dimmed) {
    const ringGeo = new THREE.RingGeometry(radius * 1.18, radius * 1.38, 32)
    const ringMat = new THREE.MeshBasicMaterial({
      color: colorHex,
      side: THREE.DoubleSide,
      transparent: true,
      opacity: 0.32
    })
    const ring = new THREE.Mesh(ringGeo, ringMat)
    ring.position.copy(pos)
    ring.rotation.x = -Math.PI / 2
    graphGroup.add(ring)
  }

  const label = makeLabelSprite(title, subtitle, `#${colorHex.toString(16).padStart(6, '0')}`, dimmed)
  label.position.set(pos.x, pos.y + radius + 0.95, pos.z)
  graphGroup.add(label)
}

function addCurvedLink(from, to, colorHex, animated = true, dashed = false) {
  const mid = new THREE.Vector3().addVectors(from, to).multiplyScalar(0.5)
  mid.y += 0.95
  const curve = new THREE.QuadraticBezierCurve3(from, mid, to)
  const points = curve.getPoints(32)
  const geo = new THREE.BufferGeometry().setFromPoints(points)
  const mat = dashed
    ? new THREE.LineDashedMaterial({ color: colorHex, dashSize: 0.35, gapSize: 0.25, transparent: true, opacity: 0.45 })
    : new THREE.LineBasicMaterial({ color: colorHex, transparent: true, opacity: 0.55 })
  const line = new THREE.Line(geo, mat)
  if (dashed) line.computeLineDistances()
  graphGroup.add(line)

  if (animated) {
    for (let k = 0; k < 2; ++k) {
      const pGeo = new THREE.SphereGeometry(0.14, 12, 12)
      const pMat = new THREE.MeshBasicMaterial({ color: colorHex })
      const dot = new THREE.Mesh(pGeo, pMat)
      graphGroup.add(dot)
      particles.push({ mesh: dot, curve, t: k * 0.5, speed: 0.0045 + Math.random() * 0.002 })
    }
  }
}

function disposeGroup(group) {
  while (group.children.length > 0) {
    const obj = group.children[0]
    group.remove(obj)
    if (obj.geometry) obj.geometry.dispose()
    if (obj.material) {
      if (obj.material.map) obj.material.map.dispose()
      obj.material.dispose()
    }
  }
}

function rebuildGraph() {
  if (!graphGroup) return
  disposeGroup(graphGroup)
  particles = []

  // 三层清晰立体架构坐标
  const gatewayPos = new THREE.Vector3(0, 5.4, 0)
  const registryPos = new THREE.Vector3(-4.2, 1.4, 0)
  const topicPos = new THREE.Vector3(5.2, 1.4, 0)

  addNodeMesh(gatewayPos, 0x6366f1, 0.72, 'Web 控制台 & 压测引擎', '127.0.0.1:8082 (HTTP)', false)
  addNodeMesh(registryPos, 0x2563eb, 0.85, 'RegisterServer 注册中心', '127.0.0.1:8081 (TCP)', false)
  const tsOnline = Boolean(props.topicServer?.online)
  addNodeMesh(
    topicPos,
    tsOnline ? 0x0ea5e9 : 0x94a3b8,
    0.78,
    'TopicServer 主题中心',
    tsOnline ? `:18086 · ${props.topicServer.topic_count || 0} 主题` : ':18086 (未启动)',
    !tsOnline
  )

  addCurvedLink(gatewayPos, registryPos, 0x6366f1, true, false)
  addCurvedLink(gatewayPos, topicPos, 0x0ea5e9, tsOnline, !tsOnline)

  // 下层左侧：RPC 集群节点弧形排布
  const visibleNodes = props.nodes.filter(n => props.showStandby || n.online)
  const count = visibleNodes.length
  const radius = Math.max(4.6, Math.min(6.4, count * 0.85))
  visibleNodes.forEach((n, idx) => {
    const angle = count === 1
      ? Math.PI / 2
      : (-Math.PI * 0.35) + (idx / Math.max(1, count - 1)) * (Math.PI * 1.15)
    const x = registryPos.x + Math.cos(angle) * radius * 0.92
    const z = Math.sin(angle) * radius * 0.72
    const pos = new THREE.Vector3(x, -3.0, z)

    const isOnline = Boolean(n.online)
    const mode = n.fault_mode || 'normal'
    const color = !isOnline ? 0x94a3b8 : mode === 'failing' ? 0xef4444 : mode === 'slow' ? 0xf59e0b : 0x10b981
    const statusTag = !isOnline
      ? '备用/离线'
      : mode === 'failing'
        ? `故障 ${n.fail_rate}%`
        : mode === 'slow'
          ? `慢节点 +${n.delay_ms}ms`
          : `${n.method_count} 方法`
    addNodeMesh(pos, color, isOnline ? 0.56 : 0.44, `RPC :${n.port}`, statusTag, !isOnline)
    addCurvedLink(pos, registryPos, color, isOnline, !isOnline)
  })

  // 下层右侧：Topic 订阅客户端弧形排布
  const tclients = props.topicClients || []
  tclients.forEach((c, idx) => {
    const span = Math.max(1, tclients.length - 1)
    const offset = tclients.length === 1 ? 0 : (idx / span - 0.5) * 5.2
    const pos = new THREE.Vector3(topicPos.x + 1.4, -3.0, offset)
    const cOnline = Boolean(c.online)
    const color = cOnline ? 0xf59e0b : 0x94a3b8
    addNodeMesh(pos, color, 0.48, c.name, `:${c.port} · 收 ${c.messages} 条`, !cOnline)
    addCurvedLink(topicPos, pos, color, cOnline && tsOnline, !(cOnline && tsOnline))
  })
}

function resetCamera() {
  if (!camera || !controls) return
  camera.position.set(1.5, 7.2, 18.5)
  controls.target.set(0.4, 0.5, 0)
  controls.update()
}

function initScene() {
  const el = mountEl.value
  if (!el) return
  const width = el.clientWidth || 800
  const height = el.clientHeight || 440

  scene = new THREE.Scene()
  scene.background = new THREE.Color(0xf8fafc)

  camera = new THREE.PerspectiveCamera(42, width / height, 0.1, 200)
  camera.position.set(1.5, 7.2, 18.5)

  renderer = new THREE.WebGLRenderer({ antialias: true, alpha: false })
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2))
  renderer.setSize(width, height)
  el.appendChild(renderer.domElement)

  controls = new OrbitControls(camera, renderer.domElement)
  controls.enableDamping = true
  controls.dampingFactor = 0.06
  controls.target.set(0.4, 0.5, 0)
  controls.minDistance = 8
  controls.maxDistance = 38
  controls.autoRotate = autoRotate.value
  controls.autoRotateSpeed = 0.65

  // 柔和科研工作室光照
  scene.add(new THREE.AmbientLight(0xffffff, 0.85))
  const dirLight = new THREE.DirectionalLight(0xffffff, 0.75)
  dirLight.position.set(10, 18, 12)
  scene.add(dirLight)

  // 底部辅助网格面增强 3D 空间纵深感
  const grid = new THREE.GridHelper(28, 28, 0xcbd5e1, 0xe2e8f0)
  grid.position.y = -4.2
  scene.add(grid)

  graphGroup = new THREE.Group()
  scene.add(graphGroup)
  rebuildGraph()

  const animate = () => {
    animId = requestAnimationFrame(animate)
    for (const p of particles) {
      p.t = (p.t + p.speed) % 1
      p.mesh.position.copy(p.curve.getPoint(p.t))
    }
    controls.autoRotate = autoRotate.value
    controls.update()
    renderer.render(scene, camera)
  }
  animate()

  resizeObserver = new ResizeObserver(() => {
    if (!el || !renderer || !camera) return
    const nw = el.clientWidth
    const nh = el.clientHeight
    if (nw > 0 && nh > 0) {
      camera.aspect = nw / nh
      camera.updateProjectionMatrix()
      renderer.setSize(nw, nh)
    }
  })
  resizeObserver.observe(el)
}

onMounted(initScene)

watch(
  () => [props.nodes, props.topicServer, props.topicClients, props.showStandby],
  rebuildGraph,
  { deep: true }
)

onUnmounted(() => {
  cancelAnimationFrame(animId)
  resizeObserver?.disconnect()
  if (graphGroup) disposeGroup(graphGroup)
  controls?.dispose()
  renderer?.dispose()
  if (renderer?.domElement && renderer.domElement.parentNode) {
    renderer.domElement.parentNode.removeChild(renderer.domElement)
  }
})
</script>

<template>
  <div class="topo3d-wrap">
    <div ref="mountEl" class="topo3d-canvas"></div>
    <div class="topo3d-toolbar">
      <el-tag size="small" effect="plain" type="info">左键旋转 · 滚轮缩放 · 右键平移</el-tag>
      <el-switch v-model="autoRotate" size="small" active-text="自动旋转" />
      <el-button size="small" @click="resetCamera">重置视角</el-button>
    </div>
  </div>
</template>

<style scoped>
.topo3d-wrap {
  position: relative;
  width: 100%;
  height: 460px;
  border-radius: 8px;
  overflow: hidden;
  border: 1px solid #e2e8f0;
  background: #f8fafc;
}
.topo3d-canvas {
  width: 100%;
  height: 100%;
}
.topo3d-toolbar {
  position: absolute;
  bottom: 12px;
  left: 12px;
  display: flex;
  align-items: center;
  gap: 10px;
  background: rgba(255, 255, 255, 0.92);
  padding: 6px 12px;
  border-radius: 8px;
  border: 1px solid #e2e8f0;
  box-shadow: 0 2px 8px rgba(15, 23, 42, 0.06);
}
</style>
