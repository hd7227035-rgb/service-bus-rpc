import { createRouter, createWebHashHistory } from 'vue-router'
import OverviewView from '../views/OverviewView.vue'
import DiscoveryView from '../views/DiscoveryView.vue'
import RpcConsoleView from '../views/RpcConsoleView.vue'
import TopicView from '../views/TopicView.vue'
import BenchmarkView from '../views/BenchmarkView.vue'

const routes = [
  { path: '/', redirect: '/overview' },
  { path: '/overview', name: 'overview', component: OverviewView, meta: { title: '系统总览与拓扑' } },
  { path: '/discovery', name: 'discovery', component: DiscoveryView, meta: { title: '服务注册与发现' } },
  { path: '/rpc', name: 'rpc', component: RpcConsoleView, meta: { title: 'RPC 调用调试台' } },
  { path: '/topics', name: 'topics', component: TopicView, meta: { title: '主题发布订阅' } },
  { path: '/benchmark', name: 'benchmark', component: BenchmarkView, meta: { title: '高并发压测与选路实验' } }
]

const router = createRouter({
  history: createWebHashHistory(),
  routes
})

router.afterEach(() => {
  const main = document.querySelector('.app-main')
  if (main) main.scrollTop = 0
})

export default router
