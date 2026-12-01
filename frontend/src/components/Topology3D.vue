<script setup>
import { onMounted, onUnmounted, ref, watch } from 'vue'
import * as THREE from 'three'
import { OrbitControls } from 'three/examples/jsm/controls/OrbitControls.js'

const props = defineProps({
  nodes: { type: Array, default: () => [] },
  consumers: { type: Array, default: () => [] },
  topicServer: { type: Object, default: () => ({ online: false, topic_count: 0 }) },
  topicClients: { type: Array, default: () => [] },
  showStandby: { type: Boolean, default: true },
  layerFilter: { type: String, default: 'all' },
  selectedId: { type: String, default: null }
})

const emit = defineEmits(['select-node'])

const mountEl = ref(null)
const autoRotate = ref(false)

let renderer = null
let scene = null
let camera = null
let controls = null
let graphGroup = null
let animId = null
let resizeObserver = null
let particles = []
let clickableMeshes = []
let pointerDownPos = null
const raycaster = new THREE.Raycaster()
const pointerNdc = new THREE.Vector2()

function makeLabelSprite(title, subtitle, accentColor, dimmed = false, selected = false) {
  const canvas = document.createElement('canvas')
  const dpr = 2
  const w = 216
  const h = 64
  canvas.width = w * dpr
  canvas.height = h * dpr
  const ctx = canvas.getContext('2d')
  ctx.scale(dpr, dpr)

  const r = 9
  ctx.fillStyle = dimmed ? 'rgba(245, 247, 251, 0.72)' : 'rgba(255, 255, 255, 0.96)'
  ctx.strokeStyle = selected ? '#0b57d0' : accentColor
  ctx.lineWidth = selected ? 3.0 : (dimmed ? 1.2 : 1.8)
  ctx.beginPath()
  ctx.roundRect(3, 3, w - 6, h - 6, r)
  ctx.fill()
  ctx.stroke()

  ctx.fillStyle = selected ? '#0b57d0' : accentColor
  ctx.beginPath()
  ctx.roundRect(3, 3, 5, h - 6, [r, 0, 0, r])
  ctx.fill()

  ctx.fillStyle = dimmed ? '#8e96a4' : '#1a1c1e'
  ctx.font = '600 13.5px -apple-system, "PingFang SC", "Microsoft YaHei", sans-serif'
  ctx.fillText(title, 14, 27, w - 24)

  ctx.fillStyle = dimmed ? '#9aa0a6' : '#444746'
  ctx.font = '11.5px ui-monospace, Menlo, Consolas, monospace'
  ctx.fillText(subtitle, 14, 47, w - 24)

  const tex = new THREE.CanvasTexture(canvas)
  tex.needsUpdate = true
  const mat = new THREE.SpriteMaterial({
    map: tex,
    transparent: true,
    opacity: dimmed ? 0.32 : 1.0,
    depthTest: true
  })
  const sprite = new THREE.Sprite(mat)
  sprite.scale.set(2.15, 0.64, 1)
  sprite.renderOrder = 2
  return sprite
}

function addNodeMesh(id, pos, colorHex, radius, title, subtitle, offline = false, dimmed = false, selected = false) {
  const geo = new THREE.SphereGeometry(radius, 32, 32)
  const effectiveOpacity = dimmed ? 0.22 : (offline ? 0.45 : 0.96)
  const mat = new THREE.MeshStandardMaterial({
    color: colorHex,
    roughness: 0.25,
    metalness: 0.12,
    transparent: true,
    opacity: effectiveOpacity
  })
  const mesh = new THREE.Mesh(geo, mat)
  mesh.position.copy(pos)
  mesh.userData.nodeId = id
  graphGroup.add(mesh)
  clickableMeshes.push(mesh)

  if (!offline || selected) {
    const ringGeo = new THREE.RingGeometry(radius * (selected ? 1.25 : 1.18), radius * (selected ? 1.52 : 1.38), 32)
    const ringMat = new THREE.MeshBasicMaterial({
      color: selected ? 0x0b57d0 : colorHex,
      side: THREE.DoubleSide,
      transparent: true,
      opacity: dimmed ? 0.08 : (selected ? 0.72 : 0.28)
    })
    const ring = new THREE.Mesh(ringGeo, ringMat)
    ring.position.copy(pos)
    ring.rotation.x = -Math.PI / 2
    graphGroup.add(ring)
  }

  const label = makeLabelSprite(title, subtitle, `#${colorHex.toString(16).padStart(6, '0')}`, dimmed, selected)
  label.position.set(pos.x, pos.y + radius + 0.68, pos.z)
  graphGroup.add(label)
}

function addCurvedLink(from, to, colorHex, { animated = true, dashed = false, bidirectional = false, arcLift = 0.85, dimmed = false } = {}) {
  const mid = new THREE.Vector3().addVectors(from, to).multiplyScalar(0.5)
  mid.y += arcLift
  const curve = new THREE.QuadraticBezierCurve3(from, mid, to)
  const points = curve.getPoints(32)
  const geo = new THREE.BufferGeometry().setFromPoints(points)
  const opacity = dimmed ? 0.09 : (dashed ? 0.5 : 0.65)
  const mat = dashed
    ? new THREE.LineDashedMaterial({ color: colorHex, dashSize: 0.35, gapSize: 0.25, transparent: true, opacity })
    : new THREE.LineBasicMaterial({ color: colorHex, transparent: true, opacity })
  const line = new THREE.Line(geo, mat)
  if (dashed) line.computeLineDistances()
  graphGroup.add(line)

  if (animated && !dimmed) {
    for (let k = 0; k < 2; ++k) {
      const pGeo = new THREE.SphereGeometry(0.12, 12, 12)
      const pMat = new THREE.MeshBasicMaterial({ color: colorHex })
      const dot = new THREE.Mesh(pGeo, pMat)
      graphGroup.add(dot)
      particles.push({ mesh: dot, curve, t: k * 0.5, speed: 0.005, reverse: false })
    }
    if (bidirectional) {
      // 响应回程粒子（浅蓝）体现请求/返回双向直连
      const rGeo = new THREE.SphereGeometry(0.11, 12, 12)
      const rMat = new THREE.MeshBasicMaterial({ color: 0x0b57d0 })
      const rDot = new THREE.Mesh(rGeo, rMat)
      graphGroup.add(rDot)
      particles.push({ mesh: rDot, curve, t: 0.25, speed: 0.005, reverse: true })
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
  clickableMeshes = []

  const showControl = props.layerFilter !== 'data'
  const showData = props.layerFilter !== 'control'
  const sel = props.selectedId

  const consumerList = props.consumers?.length
    ? props.consumers
    : [
        { id: 'gateway-console', label: '控制台调用端', total_calls: 0, targets: [] },
        { id: 'order-consumer', label: '订单业务调用端', total_calls: 0, targets: [] },
        { id: 'bench-runner', label: '压测引擎调用端', total_calls: 0, targets: [] }
      ]

  const visibleNodes = props.nodes.filter(n => props.showStandby || n.online)
  const tsOnline = Boolean(props.topicServer?.online)
  const tclients = props.topicClients || []

  // 上层双枢纽中心（拉开左右域间距）
  const registryId = 'registry'
  const topicId = 'topic-server'
  const registryPos = new THREE.Vector3(-2.6, 5.8, -1.8)
  const topicPos = new THREE.Vector3(10.0, 4.8, 0)

  // 计算哪些节点和选中节点存在直连/控制关系（用于点击聚焦淡化无关节点）
  const activeEdges = [] // { from, to, color, opts }
  const relatedIds = new Set()
  if (sel) relatedIds.add(sel)

  const consumerIds = consumerList.map(c => `consumer-${c.id}`)
  const rpcIds = visibleNodes.map(n => `rpc-${n.port}`)
  const subIds = tclients.map(c => `sub-${c.port}`)

  // 外周放射状空间排布：增大双环半径与层差，消除 8 节点标签重叠
  const posMap = {
    [registryId]: registryPos,
    [topicId]: topicPos
  }

  consumerList.forEach((c, idx) => {
    const span = Math.max(1, consumerList.length - 1)
    const z = consumerList.length === 1 ? 0 : (idx / span - 0.5) * 11.4
    posMap[`consumer-${c.id}`] = new THREE.Vector3(-10.8, -1.2, z)
  })

  const rpcCount = visibleNodes.length
  const totalRows = Math.max(1, Math.ceil(rpcCount / 2))
  visibleNodes.forEach((n, idx) => {
    const tier = rpcCount <= 4 ? 0 : (idx % 2)
    const rowIdx = rpcCount <= 4 ? idx : Math.floor(idx / 2)
    const rowSpan = rpcCount <= 4 ? Math.max(1, rpcCount - 1) : Math.max(1, totalRows - 1)
    const angle = (rpcCount <= 1 || rowSpan === 0)
      ? 0
      : (-Math.PI * 0.44) + (rowIdx / rowSpan) * (Math.PI * 0.88)
    const tierRadius = tier === 0 ? 5.8 : 10.6
    const x = -4.2 + Math.cos(angle) * tierRadius * 0.94
    const z = Math.sin(angle) * tierRadius * 1.24
    const y = tier === 0 ? -2.3 : 0.75
    posMap[`rpc-${n.port}`] = new THREE.Vector3(x, y, z)
  })

  tclients.forEach((c, idx) => {
    const span = Math.max(1, tclients.length - 1)
    const z = tclients.length === 1 ? 0 : (idx / span - 0.5) * 10.4
    posMap[`sub-${c.port}`] = new THREE.Vector3(14.8, -1.4, z)
  })

  // 收集控制面边
  if (showControl) {
    consumerIds.forEach(cid => {
      activeEdges.push({ from: registryId, to: cid, color: 0x4a7bd0, opts: { animated: true, dashed: true, arcLift: 0.4 } })
    })
    visibleNodes.forEach(n => {
      const rid = `rpc-${n.port}`
      activeEdges.push({
        from: rid,
        to: registryId,
        color: n.online ? 0x4a7bd0 : 0x9aa4b2,
        opts: { animated: Boolean(n.online), dashed: true, arcLift: 0.35 }
      })
    })
    tclients.forEach(c => {
      const sid = `sub-${c.port}`
      activeEdges.push({
        from: topicId,
        to: sid,
        color: c.online && tsOnline ? 0x0284c7 : 0x9aa4b2,
        opts: { animated: false, dashed: true, arcLift: 0.3 }
      })
    })
  }

  // 收集数据面边（水平双向流光弧线）
  if (showData) {
    const onlineRpcPorts = new Set(visibleNodes.filter(n => n.online).map(n => n.port))
    const rpcByPort = new Map(visibleNodes.map(n => [n.port, n]))

    consumerList.forEach((c, cIdx) => {
      const cid = `consumer-${c.id}`
      const targets = Array.isArray(c.targets) ? c.targets : []
      if (targets.length > 0) {
        targets.forEach(t => {
          if (!onlineRpcPorts.has(t.port)) return
          const n = rpcByPort.get(t.port)
          const mode = n?.fault_mode || 'normal'
          const cooled = t.state === 'cooling_down' || t.state === 'pending_probe'
          const color = cooled ? 0xb3261e : mode === 'failing' ? 0xb3261e : mode === 'slow' ? 0xc57600 : 0x137333
          activeEdges.push({
            from: cid,
            to: `rpc-${t.port}`,
            color,
            opts: {
              animated: !cooled,
              dashed: cooled,
              bidirectional: !cooled,
              arcLift: 0.55
            }
          })
        })
      } else if (cIdx === 0 || sel === cid) {
        // 尚无调用记录时，首端或选中消费端展示直连候选路径
        visibleNodes.filter(n => n.online).forEach(n => {
          activeEdges.push({
            from: cid,
            to: `rpc-${n.port}`,
            color: 0x137333,
            opts: { animated: true, dashed: false, bidirectional: true, arcLift: 0.55 }
          })
        })
      }
    })

    tclients.forEach(c => {
      const cOnline = Boolean(c.online)
      if (cOnline && tsOnline) {
        activeEdges.push({
          from: topicId,
          to: `sub-${c.port}`,
          color: 0x0284c7,
          opts: { animated: true, dashed: false, bidirectional: false, arcLift: 0.6 }
        })
      }
    })
  }

  if (sel) {
    for (const e of activeEdges) {
      if (e.from === sel) relatedIds.add(e.to)
      if (e.to === sel) relatedIds.add(e.from)
    }
  }
  const isDimmedNode = (id) => Boolean(sel && !relatedIds.has(id))
  const isDimmedEdge = (from, to) => Boolean(sel && from !== sel && to !== sel)

  // 绘制节点
  addNodeMesh(
    registryId, registryPos, 0x0842a0, 0.84,
    'RegisterServer 注册中心', '127.0.0.1:8081 (控制面)',
    false, isDimmedNode(registryId), sel === registryId
  )
  addNodeMesh(
    topicId, topicPos, tsOnline ? 0x0284c7 : 0x8e96a4, 0.76,
    'TopicServer 主题中心', tsOnline ? `:18086 · ${props.topicServer.topic_count || 0} 主题` : ':18086 (离线)',
    !tsOnline, isDimmedNode(topicId), sel === topicId
  )

  consumerList.forEach(c => {
    const cid = `consumer-${c.id}`
    const sub = c.total_calls > 0 ? `${c.id} · ${c.total_calls} 次调用` : `${c.id} · 待命`
    addNodeMesh(
      cid, posMap[cid], 0x0b57d0, 0.58,
      c.label, sub,
      false, isDimmedNode(cid), sel === cid
    )
  })

  visibleNodes.forEach(n => {
    const rid = `rpc-${n.port}`
    const isOnline = Boolean(n.online)
    const mode = n.fault_mode || 'normal'
    const color = !isOnline ? 0x8e96a4 : mode === 'failing' ? 0xb3261e : mode === 'slow' ? 0xc57600 : 0x137333
    const statusTag = !isOnline
      ? '备用待命'
      : mode === 'failing'
        ? `故障 ${n.fail_rate}%`
        : mode === 'slow'
          ? `慢节点 +${n.delay_ms}ms`
          : (n.qps_60s > 0 ? `${n.method_count} 方法 · ${n.qps_60s.toFixed(0)} QPS` : `${n.method_count} 方法`)
    addNodeMesh(
      rid, posMap[rid], color, isOnline ? 0.54 : 0.42,
      `RPC :${n.port}`, statusTag,
      !isOnline, isDimmedNode(rid), sel === rid
    )
  })

  tclients.forEach(c => {
    const sid = `sub-${c.port}`
    const cOnline = Boolean(c.online)
    addNodeMesh(
      sid, posMap[sid], cOnline ? 0x0284c7 : 0x8e96a4, 0.48,
      c.name, `:${c.port} · 收 ${c.messages} 条`,
      !cOnline, isDimmedNode(sid), sel === sid
    )
  })

  // 绘制连线
  for (const e of activeEdges) {
    const fromPos = posMap[e.from]
    const toPos = posMap[e.to]
    if (!fromPos || !toPos) continue
    addCurvedLink(fromPos, toPos, e.color, {
      ...e.opts,
      dimmed: isDimmedEdge(e.from, e.to)
    })
  }
}

function resetCamera() {
  if (!camera || !controls) return
  camera.position.set(1.5, 11.8, 27.5)
  controls.target.set(1.5, 0.2, 0)
  controls.update()
}

function onPointerDown(e) {
  pointerDownPos = { x: e.clientX, y: e.clientY }
}

function onPointerUp(e) {
  if (!pointerDownPos || !renderer || !camera) return
  const dx = e.clientX - pointerDownPos.x
  const dy = e.clientY - pointerDownPos.y
  pointerDownPos = null
  if (Math.hypot(dx, dy) > 6) return // 拖拽旋转不触发点击

  const rect = renderer.domElement.getBoundingClientRect()
  pointerNdc.x = ((e.clientX - rect.left) / rect.width) * 2 - 1
  pointerNdc.y = -((e.clientY - rect.top) / rect.height) * 2 + 1
  raycaster.setFromCamera(pointerNdc, camera)
  const hits = raycaster.intersectObjects(clickableMeshes, false)
  if (hits.length > 0) {
    const clickedId = hits[0].object.userData.nodeId
    emit('select-node', clickedId === props.selectedId ? null : clickedId)
  } else {
    emit('select-node', null)
  }
}

function initScene() {
  const el = mountEl.value
  if (!el) return
  const width = el.clientWidth || 800
  const height = el.clientHeight || 480

  scene = new THREE.Scene()
  scene.background = new THREE.Color(0xf8fafd)

  camera = new THREE.PerspectiveCamera(42, width / height, 0.1, 200)
  camera.position.set(1.5, 11.8, 27.5)

  renderer = new THREE.WebGLRenderer({ antialias: true, alpha: false })
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2))
  renderer.setSize(width, height)
  el.appendChild(renderer.domElement)
  renderer.domElement.addEventListener('pointerdown', onPointerDown)
  renderer.domElement.addEventListener('pointerup', onPointerUp)

  controls = new OrbitControls(camera, renderer.domElement)
  controls.enableDamping = true
  controls.dampingFactor = 0.06
  controls.target.set(1.5, 0.2, 0)
  controls.minDistance = 8
  controls.maxDistance = 52
  controls.autoRotate = autoRotate.value
  controls.autoRotateSpeed = 0.6

  scene.add(new THREE.AmbientLight(0xffffff, 0.9))
  const dirLight = new THREE.DirectionalLight(0xffffff, 0.7)
  dirLight.position.set(10, 18, 12)
  scene.add(dirLight)

  const grid = new THREE.GridHelper(40, 40, 0xc2cad6, 0xe8ecf2)
  grid.position.y = -3.4
  scene.add(grid)

  graphGroup = new THREE.Group()
  scene.add(graphGroup)
  rebuildGraph()

  const animate = () => {
    animId = requestAnimationFrame(animate)
    for (const p of particles) {
      p.t = (p.t + p.speed) % 1
      const u = p.reverse ? (1 - p.t) : p.t
      p.mesh.position.copy(p.curve.getPoint(u))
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
  () => [props.nodes, props.consumers, props.topicServer, props.topicClients, props.showStandby, props.layerFilter, props.selectedId],
  rebuildGraph,
  { deep: true }
)

onUnmounted(() => {
  cancelAnimationFrame(animId)
  resizeObserver?.disconnect()
  if (renderer?.domElement) {
    renderer.domElement.removeEventListener('pointerdown', onPointerDown)
    renderer.domElement.removeEventListener('pointerup', onPointerUp)
  }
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
      <span class="topo3d-hint">左键旋转 · 点击球体聚焦链路 · 滚轮缩放</span>
      <el-switch v-model="autoRotate" size="small" active-text="自动旋转" />
      <el-button size="small" @click="resetCamera">重置视角</el-button>
    </div>
  </div>
</template>

<style scoped>
.topo3d-wrap {
  position: relative;
  width: 100%;
  height: 490px;
  overflow: hidden;
  background: var(--bg-canvas);
}

.topo3d-canvas {
  width: 100%;
  height: 100%;
  cursor: grab;
}

.topo3d-canvas:active {
  cursor: grabbing;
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
  font-size: 0.8125rem;
  color: var(--text-muted);
}
</style>
