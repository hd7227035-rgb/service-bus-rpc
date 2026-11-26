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

  // 圆角卡片背景（Google Console 极简白底高对比度）
  const r = 10
  ctx.fillStyle = dimmed ? 'rgba(245, 247, 251, 0.88)' : 'rgba(255, 255, 255, 0.97)'
  ctx.strokeStyle = accentColor
  ctx.lineWidth = dimmed ? 1.5 : 2.2
  ctx.beginPath()
  ctx.roundRect(4, 4, w - 8, h - 8, r)
  ctx.fill()
  ctx.stroke()

  // 左侧色条
  ctx.fillStyle = accentColor
  ctx.beginPath()
  ctx.roundRect(4, 4, 6, h - 8, [r, 0, 0, r])
  ctx.fill()

  ctx.fillStyle = dimmed ? '#5a5f66' : '#1a1c1e'
  ctx.font = '600 15px -apple-system, "PingFang SC", "Microsoft YaHei", sans-serif'
  ctx.fillText(title, 18, 32)

  ctx.fillStyle = '#444746'
  ctx.font = '12.5px ui-monospace, Menlo, Consolas, monospace'
  ctx.fillText(subtitle, 18, 55)

  const tex = new THREE.CanvasTexture(canvas)
  tex.needsUpdate = true
  const mat = new THREE.SpriteMaterial({ map: tex, transparent: true, depthTest: false })
  const sprite = new THREE.Sprite(mat)
  sprite.scale.set(3.55, 1.04, 1)
  return sprite
}

function addNodeMesh(pos, colorHex, radius, title, subtitle, dimmed = false) {
  const geo = new THREE.SphereGeometry(radius, 32, 32)
  const mat = new THREE.MeshStandardMaterial({
    color: colorHex,
    roughness: 0.25,
    metalness: 0.12,
    transparent: dimmed,
    opacity: dimmed ? 0.42 : 0.96
  })
  const mesh = new THREE.Mesh(geo, mat)
  mesh.position.copy(pos)
  graphGroup.add(mesh)

  if (!dimmed) {
    const ringGeo = new THREE.RingGeometry(radius * 1.18, radius * 1.38, 32)
    const ringMat = new THREE.MeshBasicMaterial({
      color: colorHex,
      side: THREE.DoubleSide,
      transparent: true,
      opacity: 0.28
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

  const gatewayPos = new THREE.Vector3(0, 5.4, 0)
  const registryPos = new THREE.Vector3(-4.2, 1.4, 0)
  const topicPos = new THREE.Vector3(5.2, 1.4, 0)

  addNodeMesh(gatewayPos, 0x0b57d0, 0.72, 'Web 控制台 & 压测引擎', '127.0.0.1:8082 (HTTP)', false)
  addNodeMesh(registryPos, 0x0842a0, 0.85, 'RegisterServer 注册中心', '127.0.0.1:8081 (TCP)', false)
  const tsOnline = Boolean(props.topicServer?.online)
  addNodeMesh(
    topicPos,
    tsOnline ? 0x0284c7 : 0x8e96a4,
    0.78,
    'TopicServer 主题中心',
    tsOnline ? `:18086 · ${props.topicServer.topic_count || 0} 主题` : ':18086 (未启动)',
    !tsOnline
  )

  addCurvedLink(gatewayPos, registryPos, 0x0b57d0, true, false)
  addCurvedLink(gatewayPos, topicPos, tsOnline ? 0x0284c7 : 0x8e96a4, tsOnline, !tsOnline)

  // 下层左侧：RPC 集群节点弧形排布
  const visibleNodes = props.nodes.filter(n => props.showStandby || n.online)
  const count = visibleNodes.length
  const radius = Math.max(5.2, Math.min(7.2, count * 0.92))
  visibleNodes.forEach((n, idx) => {
    const angle = count === 1
      ? Math.PI / 2
      : (-Math.PI * 0.55) + (idx / Math.max(1, count - 1)) * (Math.PI * 1.4)
    const x = registryPos.x + Math.cos(angle) * radius * 0.95
    const z = Math.sin(angle) * radius * 0.82
    const pos = new THREE.Vector3(x, -3.0, z)

    const isOnline = Boolean(n.online)
    const mode = n.fault_mode || 'normal'
    const color = !isOnline ? 0x8e96a4 : mode === 'failing' ? 0xb3261e : mode === 'slow' ? 0xc57600 : 0x137333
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
    const color = cOnline ? 0x0284c7 : 0x8e96a4
    addNodeMesh(pos, color, 0.48, c.name, `:${c.port} · 收 ${c.messages} 条`, !cOnline)
    addCurvedLink(topicPos, pos, color, cOnline && tsOnline, !(cOnline && tsOnline))
  })
}

function resetCamera() {
  if (!camera || !controls) return
  camera.position.set(1.8, 8.8, 22.0)
  controls.target.set(0.4, 0.4, 0)
  controls.update()
}

function initScene() {
  const el = mountEl.value
  if (!el) return
  const width = el.clientWidth || 800
  const height = el.clientHeight || 440

  scene = new THREE.Scene()
  scene.background = new THREE.Color(0xf8fafd)

  camera = new THREE.PerspectiveCamera(42, width / height, 0.1, 200)
  camera.position.set(1.8, 8.8, 22.0)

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

  scene.add(new THREE.AmbientLight(0xffffff, 0.88))
  const dirLight = new THREE.DirectionalLight(0xffffff, 0.72)
  dirLight.position.set(10, 18, 12)
  scene.add(dirLight)

  const grid = new THREE.GridHelper(28, 28, 0xc2cad6, 0xe8ecf2)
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
      <span class="topo3d-hint">左键旋转 · 滚轮缩放 · 右键平移</span>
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
  overflow: hidden;
  background: var(--bg-canvas);
}

.topo3d-canvas {
  width: 100%;
  height: 100%;
}

.topo3d-toolbar {
  position: absolute;
  bottom: 0.75rem;
  left: 0.75rem;
  display: flex;
  align-items: center;
  gap: 0.75rem;
  background: rgba(255, 255, 255, 0.94);
  padding: 0.375rem 0.75rem;
  border-radius: var(--radius-md);
  border: 1px solid var(--border-hairline);
  box-shadow: var(--shadow-raised);
}

.topo3d-hint {
  font-size: 0.75rem;
  color: var(--text-muted);
}
</style>
