<script setup>
import { Handle, Position } from '@vue-flow/core'

defineProps({
  data: { type: Object, required: true }
})
</script>

<template>
  <div class="topo-card" :class="[`role-${data.role}`, `state-${data.status}`]">
    <Handle type="target" :position="Position.Top" class="topo-handle" />
    <Handle type="target" :position="Position.Left" class="topo-handle" />

    <div class="topo-card-head">
      <span class="topo-dot" :class="`dot-${data.status}`"></span>
      <span class="topo-title">{{ data.title }}</span>
      <span v-if="data.badge" class="topo-badge" :class="`badge-${data.status}`">{{ data.badge }}</span>
    </div>
    <div class="topo-addr mono">{{ data.subtitle }}</div>
    <div v-if="data.meta" class="topo-meta">{{ data.meta }}</div>

    <Handle type="source" :position="Position.Bottom" class="topo-handle" />
    <Handle type="source" :position="Position.Right" class="topo-handle" />
  </div>
</template>

<style scoped>
.topo-card {
  min-width: 178px;
  max-width: 215px;
  background: #ffffff;
  border: 1.5px solid #cbd5e1;
  border-radius: 10px;
  padding: 10px 12px;
  box-shadow: 0 3px 10px rgba(15, 23, 42, 0.06);
  transition: transform 0.15s ease, box-shadow 0.15s ease;
}
.topo-card:hover {
  box-shadow: 0 6px 18px rgba(15, 23, 42, 0.12);
}
.role-gateway { border-color: #6366f1; border-top: 3.5px solid #6366f1; }
.role-registry { border-color: #2563eb; border-top: 3.5px solid #2563eb; }
.role-topic { border-color: #0ea5e9; border-top: 3.5px solid #0ea5e9; }
.role-rpc.state-online { border-color: #10b981; border-top: 3.5px solid #10b981; }
.role-rpc.state-slow { border-color: #f59e0b; border-top: 3.5px solid #f59e0b; background: #fffbeb; }
.role-rpc.state-failing { border-color: #ef4444; border-top: 3.5px solid #ef4444; background: #fef2f2; }
.role-rpc.state-offline { border-style: dashed; border-color: #cbd5e1; background: #f8fafc; opacity: 0.72; }
.role-client.state-online { border-color: #f59e0b; border-top: 3.5px solid #f59e0b; }
.role-client.state-offline { border-style: dashed; border-color: #cbd5e1; opacity: 0.65; }

.topo-card-head {
  display: flex;
  align-items: center;
  gap: 6px;
  margin-bottom: 4px;
}
.topo-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  flex-shrink: 0;
}
.dot-online { background: #10b981; box-shadow: 0 0 0 3px rgba(16, 185, 129, 0.2); }
.dot-slow { background: #f59e0b; box-shadow: 0 0 0 3px rgba(245, 158, 11, 0.25); }
.dot-failing { background: #ef4444; box-shadow: 0 0 0 3px rgba(239, 68, 68, 0.25); }
.dot-offline { background: #94a3b8; }

.topo-title {
  font-size: 12.5px;
  font-weight: 700;
  color: #0f172a;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  flex: 1;
}
.topo-badge {
  font-size: 10px;
  font-weight: 600;
  padding: 1px 6px;
  border-radius: 99px;
}
.badge-online { background: #ecfdf5; color: #059669; }
.badge-slow { background: #fef3c7; color: #b45309; }
.badge-failing { background: #fee2e2; color: #dc2626; }
.badge-offline { background: #e2e8f0; color: #64748b; }

.topo-addr {
  font-size: 11px;
  color: #475569;
}
.topo-meta {
  font-size: 11px;
  color: #64748b;
  margin-top: 4px;
  padding-top: 4px;
  border-top: 1px dashed #e2e8f0;
}
.topo-handle {
  width: 7px !important;
  height: 7px !important;
  background: #94a3b8 !important;
  border: 1.5px solid #ffffff !important;
}
</style>
