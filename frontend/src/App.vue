<script setup>
import { computed } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import {
  DataAnalysis,
  Connection,
  Promotion,
  ChatLineSquare,
  Odometer
} from '@element-plus/icons-vue'

const route = useRoute()
const router = useRouter()

const menus = [
  { path: '/overview', label: '系统总览与拓扑', icon: DataAnalysis },
  { path: '/discovery', label: '服务注册与发现', icon: Connection },
  { path: '/rpc', label: 'RPC 调用调试台', icon: Promotion },
  { path: '/topics', label: '主题发布订阅', icon: ChatLineSquare },
  { path: '/benchmark', label: '高并发与自适应选路', icon: Odometer }
]

const currentTitle = computed(() => route.meta?.title || '控制台')

function navigate(path) {
  router.push(path)
}
</script>

<template>
  <el-container class="app-shell">
    <el-aside width="236px" class="app-aside">
      <div class="brand-box" @click="navigate('/overview')">
        <div class="brand-logo">SB</div>
        <div class="brand-text">
          <div class="brand-name">ServiceBus RPC</div>
          <div class="brand-sub">分布式服务总线控制台</div>
        </div>
      </div>

      <div class="menu-section-label">核心治理与演示</div>
      <nav class="nav-list">
        <button
          v-for="item in menus"
          :key="item.path"
          class="nav-btn"
          :class="{ active: route.path === item.path }"
          @click="navigate(item.path)"
        >
          <el-icon :size="17"><component :is="item.icon" /></el-icon>
          <span>{{ item.label }}</span>
        </button>
      </nav>

      <div class="aside-footer">
        <div class="aside-badge">
          <span class="pulse-dot"></span>
          <span>C++17 · Muduo · MySQL</span>
        </div>
        <div class="aside-tip">毕业设计答辩演示控制台</div>
      </div>
    </el-aside>

    <el-container class="app-main-wrap">
      <el-header height="54px" class="app-header">
        <div class="header-left">
          <span class="header-crumb">ServiceBus</span>
          <span class="header-sep">/</span>
          <span class="header-current">{{ currentTitle }}</span>
        </div>
        <div class="header-right">
          <el-tag type="success" effect="light" round size="small">本地集群节点 127.0.0.1</el-tag>
          <el-tag type="info" effect="plain" size="small">HTTP 8082 · Registry 8081</el-tag>
        </div>
      </el-header>

      <el-main class="app-main">
        <router-view />
      </el-main>
    </el-container>
  </el-container>
</template>

<style scoped>
.app-shell {
  height: 100vh;
  overflow: hidden;
}
.app-aside {
  background: #0f172a;
  color: #cbd5e1;
  display: flex;
  flex-direction: column;
  padding: 18px 14px;
  border-right: 1px solid #1e293b;
}
.brand-box {
  display: flex;
  align-items: center;
  gap: 12px;
  padding: 6px 8px 18px;
  border-bottom: 1px solid rgba(148, 163, 184, 0.14);
  cursor: pointer;
}
.brand-logo {
  width: 36px;
  height: 36px;
  border-radius: 9px;
  background: linear-gradient(135deg, #3b82f6, #6366f1);
  color: #ffffff;
  font-weight: 800;
  font-size: 14px;
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}
.brand-name {
  color: #f8fafc;
  font-weight: 700;
  font-size: 15px;
  line-height: 1.2;
}
.brand-sub {
  color: #94a3b8;
  font-size: 11px;
  margin-top: 2px;
}
.menu-section-label {
  font-size: 11px;
  color: #64748b;
  font-weight: 600;
  padding: 18px 10px 8px;
  letter-spacing: 0.05em;
}
.nav-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  flex: 1;
}
.nav-btn {
  display: flex;
  align-items: center;
  gap: 10px;
  width: 100%;
  padding: 11px 12px;
  border: none;
  border-radius: 8px;
  background: transparent;
  color: #cbd5e1;
  font-size: 13.5px;
  font-weight: 500;
  cursor: pointer;
  transition: all 0.16s ease;
  text-align: left;
}
.nav-btn:hover {
  background: #1e293b;
  color: #ffffff;
}
.nav-btn.active {
  background: linear-gradient(90deg, #2563eb, #3b82f6);
  color: #ffffff;
  font-weight: 600;
  box-shadow: 0 4px 12px rgba(37, 99, 235, 0.28);
}
.aside-footer {
  padding-top: 14px;
  border-top: 1px solid rgba(148, 163, 184, 0.14);
}
.aside-badge {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12px;
  color: #e2e8f0;
}
.pulse-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: #22c55e;
  box-shadow: 0 0 0 3px rgba(34, 197, 94, 0.22);
}
.aside-tip {
  margin-top: 6px;
  font-size: 11px;
  color: #64748b;
}
.app-main-wrap {
  display: flex;
  flex-direction: column;
  min-width: 0;
  height: 100vh;
}
.app-header {
  background: #ffffff;
  border-bottom: 1px solid #e2e8f0;
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0 24px;
}
.header-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 14px;
}
.header-crumb {
  color: #64748b;
}
.header-sep {
  color: #cbd5e1;
}
.header-current {
  font-weight: 600;
  color: #0f172a;
}
.header-right {
  display: flex;
  align-items: center;
  gap: 10px;
}
.app-main {
  padding: 20px 24px;
  overflow-y: auto;
}
</style>
