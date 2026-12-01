<script setup>
import { computed, ref } from 'vue'
import { useRoute, useRouter } from 'vue-router'

const route = useRoute()
const router = useRouter()
const mobileNavOpen = ref(false)

const navSections = [
  {
    label: '监控与治理',
    items: [
      { path: '/overview', label: '系统总览与拓扑', key: 'overview' },
      { path: '/discovery', label: '服务注册与发现', key: 'discovery' }
    ]
  },
  {
    label: '调试与实验',
    items: [
      { path: '/rpc', label: 'RPC 调用调试台', key: 'rpc' },
      { path: '/topics', label: '主题发布订阅', key: 'topics' },
      { path: '/benchmark', label: '高并发与自适应选路', key: 'benchmark' }
    ]
  }
]

const currentTitle = computed(() => route.meta?.title || '控制台')

function navigate(path) {
  mobileNavOpen.value = false
  router.push(path)
}

function refreshCurrentView() {
  window.dispatchEvent(new CustomEvent('servicebus:refresh'))
}
</script>

<template>
  <div class="app-shell">
    <!-- 左侧导航栏（Google Console 极简浅灰蓝侧栏） -->
    <aside class="side-rail" :class="{ 'mobile-open': mobileNavOpen }" aria-label="主控制台导航">
      <button type="button" class="brand-block" @click="navigate('/overview')">
        <div class="brand-mark" aria-hidden="true">
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
            <rect x="3" y="3" width="6" height="6" rx="1.5" />
            <rect x="15" y="3" width="6" height="6" rx="1.5" />
            <rect x="9" y="15" width="6" height="6" rx="1.5" />
            <path d="M6 9v2a2 2 0 0 0 2 2h8a2 2 0 0 0 2-2V9" />
            <path d="M12 13v2" />
          </svg>
        </div>
        <div class="brand-copy">
          <div class="brand-title">ServiceBus RPC</div>
          <div class="brand-sub">分布式服务总线</div>
        </div>
      </button>

      <nav class="rail-nav">
        <template v-for="section in navSections" :key="section.label">
          <div class="nav-section-label">{{ section.label }}</div>
          <ul class="nav-list">
            <li v-for="item in section.items" :key="item.path">
              <button
                type="button"
                class="nav-btn"
                :aria-current="route.path === item.path ? 'page' : undefined"
                @click="navigate(item.path)"
              >
                <svg v-if="item.key === 'overview'" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
                  <rect x="3" y="3" width="7" height="9" rx="1.5" />
                  <rect x="14" y="3" width="7" height="5" rx="1.5" />
                  <rect x="14" y="12" width="7" height="9" rx="1.5" />
                  <rect x="3" y="16" width="7" height="5" rx="1.5" />
                </svg>
                <svg v-else-if="item.key === 'discovery'" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
                  <path d="M4 6h16M4 12h16M4 18h10" />
                  <circle cx="19" cy="18" r="2" />
                </svg>
                <svg v-else-if="item.key === 'rpc'" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
                  <polyline points="4 17 10 11 4 5" />
                  <line x1="12" y1="19" x2="20" y2="19" />
                </svg>
                <svg v-else-if="item.key === 'topics'" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
                  <path d="M4 11a9 9 0 0 1 9 9" />
                  <path d="M4 4a16 16 0 0 1 16 16" />
                  <circle cx="5" cy="19" r="1.5" />
                </svg>
                <svg v-else viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
                  <line x1="18" y1="20" x2="18" y2="10" />
                  <line x1="12" y1="20" x2="12" y2="4" />
                  <line x1="6" y1="20" x2="6" y2="14" />
                </svg>
                <span>{{ item.label }}</span>
              </button>
            </li>
          </ul>
        </template>
      </nav>

      <div class="rail-footer">
        <div class="status-chip status-ok">
          <svg width="14" height="14" viewBox="0 0 16 16" fill="currentColor" aria-hidden="true">
            <circle cx="8" cy="8" r="4" />
          </svg>
          <span>注册与主题中心受控</span>
        </div>
        <div class="mono rail-endpoint">127.0.0.1:8081 · C++17</div>
      </div>
    </aside>

    <!-- 窄屏遮罩 -->
    <div v-if="mobileNavOpen" class="mobile-backdrop" @click="mobileNavOpen = false"></div>

    <!-- 紧凑单行顶部通栏 -->
    <header class="topbar">
      <div class="crumb-group">
        <button
          type="button"
          class="mobile-menu-btn"
          aria-label="展开导航菜单"
          :aria-expanded="mobileNavOpen"
          @click="mobileNavOpen = !mobileNavOpen"
        >
          <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
            <line x1="4" y1="7" x2="20" y2="7" />
            <line x1="4" y1="12" x2="20" y2="12" />
            <line x1="4" y1="17" x2="20" y2="17" />
          </svg>
        </button>
        <span class="crumb-root">ServiceBus</span>
        <span class="crumb-sep" aria-hidden="true">/</span>
        <strong class="crumb-current">{{ currentTitle }}</strong>
        <button type="button" class="cluster-pill-btn mono" popovertarget="cluster-popover">
          <span class="status-ok" aria-hidden="true">●</span>
          <span>local-cluster :8081</span>
        </button>
      </div>

      <div class="topbar-actions">
        <span class="endpoint-hint mono">HTTP :8082 · Topic :18086</span>
        <button type="button" class="topbar-btn" @click="refreshCurrentView">
          <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
            <path d="M21 12a9 9 0 1 1-2.64-6.36" />
            <polyline points="21 3 21 9 15 9" />
          </svg>
          <span>刷新</span>
        </button>
      </div>
    </header>

    <!-- 原生 Top-Layer 集群控制面详情浮层 -->
    <section id="cluster-popover" popover="auto" aria-label="集群连接端点详情">
      <div class="popover-title">本地控制面端点</div>
      <div class="popover-grid">
        <div>注册中心 TCP：<span class="mono popover-val">127.0.0.1:8081</span></div>
        <div>控制台网关 HTTP：<span class="mono popover-val">127.0.0.1:8082</span></div>
        <div>主题中心 Broker：<span class="mono popover-val">127.0.0.1:18086</span></div>
        <div>协议与引擎：<span class="mono popover-val">Muduo · Beast · MySQL</span></div>
      </div>
    </section>

    <!-- 主工作区（保留 .app-main 类供 router.afterEach 滚动重置） -->
    <main class="workspace app-main">
      <router-view />
    </main>
  </div>
</template>

<style scoped>
.app-shell {
  display: grid;
  grid-template-columns: 15.25rem minmax(0, 1fr);
  grid-template-rows: auto minmax(0, 1fr);
  grid-template-areas:
    "rail topbar"
    "rail workspace";
  height: 100dvh;
  overflow: hidden;
}

/* 左侧极简浅灰蓝导航栏 */
.side-rail {
  grid-area: rail;
  background: var(--bg-rail);
  border-inline-end: 1px solid var(--border-hairline);
  display: flex;
  flex-direction: column;
  padding: 1rem 0.75rem;
  min-inline-size: 0;
  overflow-y: auto;
}

.brand-block {
  appearance: none;
  border: none;
  background: transparent;
  inline-size: 100%;
  text-align: start;
  font: inherit;
  display: flex;
  align-items: center;
  gap: 0.625rem;
  padding: 0.375rem 0.625rem 1rem;
  margin-block-end: 0.5rem;
  border-block-end: 1px solid var(--border-hairline);
  cursor: pointer;
}

.brand-block:focus-visible {
  outline: none;
  border-radius: var(--radius-md);
  box-shadow: var(--focus-ring);
}

.brand-mark {
  inline-size: 1.875rem;
  block-size: 1.875rem;
  border-radius: 7px;
  background: var(--accent);
  color: #ffffff;
  display: grid;
  place-items: center;
  flex-shrink: 0;
}

.brand-copy {
  min-inline-size: 0;
}

.brand-title {
  font-size: 1rem;
  font-weight: 600;
  letter-spacing: -0.01em;
  line-height: 1.25;
  color: var(--text-primary);
}

.brand-sub {
  font-size: 0.8125rem;
  color: var(--text-muted);
  line-height: 1.25;
}

.rail-nav {
  flex: 1;
  display: flex;
  flex-direction: column;
}

.nav-section-label {
  font-size: 0.8125rem;
  font-weight: 600;
  color: var(--text-muted);
  padding: 0.75rem 0.75rem 0.375rem;
}

.nav-list {
  list-style: none;
  margin: 0;
  padding: 0;
  display: flex;
  flex-direction: column;
  gap: 0.125rem;
}

.nav-btn {
  position: relative;
  inline-size: 100%;
  min-block-size: 2.5rem;
  padding: 0.4375rem 0.75rem;
  border: none;
  border-radius: var(--radius-nav);
  background: transparent;
  color: var(--text-secondary);
  font: inherit;
  font-size: 0.90625rem;
  display: flex;
  align-items: center;
  gap: 0.625rem;
  text-align: start;
  cursor: pointer;
  transition: background-color 0.12s ease, color 0.12s ease;
}

.nav-btn:hover {
  background: var(--bg-hover);
  color: var(--text-primary);
}

.nav-btn:focus-visible,
.topbar-btn:focus-visible,
.cluster-pill-btn:focus-visible,
.mobile-menu-btn:focus-visible {
  outline: none;
  box-shadow: var(--focus-ring);
}

.nav-btn svg {
  inline-size: 1rem;
  block-size: 1rem;
  flex-shrink: 0;
  opacity: 0.88;
}

.nav-btn span {
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  min-inline-size: 0;
}

.nav-btn[aria-current="page"] {
  background: var(--accent-soft);
  color: var(--accent-ink);
  font-weight: 600;
}

.rail-footer {
  margin-block-start: auto;
  padding: 0.875rem 0.625rem 0.25rem;
  border-block-start: 1px solid var(--border-hairline);
  font-size: 0.8125rem;
  color: var(--text-secondary);
  display: flex;
  flex-direction: column;
  gap: 0.375rem;
}

.rail-endpoint {
  color: var(--text-muted);
  font-size: 0.8125rem;
}

/* 紧凑单行顶部通栏 */
.topbar {
  grid-area: topbar;
  min-block-size: 3.375rem;
  padding: 0.5rem 1.75rem;
  background: var(--bg-surface);
  border-block-end: 1px solid var(--border-hairline);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1rem;
  z-index: 10;
}

.crumb-group {
  display: flex;
  align-items: center;
  gap: 0.5rem;
  min-inline-size: 0;
  font-size: 0.90625rem;
}

.crumb-root {
  color: var(--text-muted);
}

.crumb-sep {
  color: var(--text-muted);
}

.crumb-current {
  font-weight: 600;
  color: var(--text-primary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.cluster-pill-btn {
  anchor-name: --cluster-trigger;
  display: inline-flex;
  align-items: center;
  gap: 0.4375rem;
  padding: 0.25rem 0.625rem;
  border-radius: var(--radius-sm);
  border: 1px solid var(--border-hairline);
  background: var(--bg-subtle);
  color: var(--text-secondary);
  font: inherit;
  font-size: 0.8125rem;
  cursor: pointer;
  white-space: nowrap;
}

.cluster-pill-btn:hover {
  background: var(--bg-hover);
  color: var(--text-primary);
}

/* 原生 Top-Layer Popover */
#cluster-popover {
  position: fixed;
  margin: 0.375rem 0 0;
  padding: 0.875rem 1rem;
  border: 1px solid var(--border-hairline);
  border-radius: var(--radius-panel);
  background: var(--bg-surface);
  box-shadow: 0 8px 24px rgba(15, 23, 42, 0.12);
  color: var(--text-primary);
  inline-size: min(22rem, calc(100dvw - 2rem));
  inset: auto;
  inset-block-start: 3.35rem;
  inset-inline-start: 17rem;
  position-anchor: --cluster-trigger;
  inset-block-start: anchor(bottom);
  inset-inline-start: anchor(left);
}

#cluster-popover::backdrop {
  background: rgba(15, 23, 42, 0.08);
}

.popover-title {
  font-weight: 600;
  font-size: 0.9375rem;
  margin-block-end: 0.5rem;
}

.popover-grid {
  display: grid;
  gap: 0.375rem;
  font-size: 0.84375rem;
  color: var(--text-secondary);
}

.popover-val {
  color: var(--text-primary);
}

.topbar-actions {
  display: flex;
  align-items: center;
  gap: 0.625rem;
  flex-shrink: 0;
}

.endpoint-hint {
  font-size: 0.8125rem;
  color: var(--text-muted);
}

.topbar-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 0.375rem;
  min-block-size: 2.125rem;
  padding: 0.3125rem 0.75rem;
  border-radius: var(--radius-sm);
  border: 1px solid var(--border-hairline);
  background: var(--bg-surface);
  color: var(--text-primary);
  font: inherit;
  font-size: 0.875rem;
  font-weight: 500;
  cursor: pointer;
  transition: background-color 0.12s ease, border-color 0.12s ease;
}

.topbar-btn:hover {
  background: var(--bg-subtle);
  border-color: var(--border-control);
}

/* 主工作区 */
.workspace {
  grid-area: workspace;
  padding: 1.5rem 1.75rem 2.5rem;
  min-inline-size: 0;
  overflow-y: auto;
}

.mobile-menu-btn {
  display: none;
  align-items: center;
  justify-content: center;
  inline-size: 2rem;
  block-size: 2rem;
  border-radius: var(--radius-sm);
  border: 1px solid var(--border-hairline);
  background: var(--bg-surface);
  color: var(--text-primary);
  cursor: pointer;
}

.mobile-backdrop {
  display: none;
}

@media (max-width: 960px) {
  .app-shell {
    grid-template-columns: 1fr;
    grid-template-areas:
      "topbar"
      "workspace";
  }

  .mobile-menu-btn {
    display: inline-flex;
  }

  .side-rail {
    position: fixed;
    inset-block: 0;
    inset-inline-start: 0;
    inline-size: 15.25rem;
    z-index: 40;
    transform: translateX(-100%);
    transition: transform 0.2s ease;
  }

  .side-rail.mobile-open {
    transform: translateX(0);
    box-shadow: 4px 0 24px rgba(15, 23, 42, 0.14);
  }

  .mobile-backdrop {
    display: block;
    position: fixed;
    inset: 0;
    background: rgba(15, 23, 42, 0.24);
    z-index: 30;
  }

  .topbar {
    padding: 0.5rem 1rem;
  }

  .workspace {
    padding: 1.125rem 1rem 2rem;
  }

  .endpoint-hint,
  .cluster-pill-btn {
    display: none;
  }
}
</style>
