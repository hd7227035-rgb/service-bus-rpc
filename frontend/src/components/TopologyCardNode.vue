<script setup>
import { Handle, Position } from '@vue-flow/core'

defineProps({
  data: { type: Object, required: true }
})
</script>

<template>
  <div
    class="topo-card"
    :class="[
      `role-${data.role}`,
      `state-${data.status}`,
      { 'is-selected': data.selected, 'is-dimmed': data.dimmed }
    ]"
  >
    <Handle id="t-top" type="target" :position="Position.Top" class="topo-handle" />
    <Handle id="s-top" type="source" :position="Position.Top" class="topo-handle topo-handle-ghost" />
    <Handle id="t-left" type="target" :position="Position.Left" class="topo-handle" />
    <Handle id="s-left" type="source" :position="Position.Left" class="topo-handle topo-handle-ghost" />

    <div class="topo-card-head">
      <span class="topo-dot" :class="`dot-${data.status}`" aria-hidden="true"></span>
      <span class="topo-title" :title="data.title">{{ data.title }}</span>
      <span v-if="data.badge" class="topo-badge" :class="`badge-${data.status}`">{{ data.badge }}</span>
    </div>
    <div class="topo-addr mono tabular">{{ data.subtitle }}</div>
    <div v-if="data.meta" class="topo-meta tabular">{{ data.meta }}</div>

    <Handle id="s-bottom" type="source" :position="Position.Bottom" class="topo-handle" />
    <Handle id="t-bottom" type="target" :position="Position.Bottom" class="topo-handle topo-handle-ghost" />
    <Handle id="s-right" type="source" :position="Position.Right" class="topo-handle" />
    <Handle id="t-right" type="target" :position="Position.Right" class="topo-handle topo-handle-ghost" />
  </div>
</template>

<style scoped>
.topo-card {
  min-width: 12.25rem;
  max-width: 14.25rem;
  background: var(--bg-surface);
  border: 1px solid var(--border-hairline);
  border-radius: 8px;
  padding: 0.625rem 0.75rem;
  box-shadow: var(--shadow-raised);
  cursor: pointer;
  transition: border-color 0.14s ease, box-shadow 0.14s ease, opacity 0.18s ease, transform 0.14s ease;
}

.topo-card:hover {
  border-color: var(--border-control);
  box-shadow: 0 3px 10px rgba(16, 24, 40, 0.1);
}

.topo-card.is-selected {
  border-color: var(--accent) !important;
  box-shadow: 0 0 0 2px rgba(11, 87, 208, 0.25), 0 4px 14px rgba(11, 87, 208, 0.14);
}

.topo-card.is-dimmed {
  opacity: 0.22;
}

.role-consumer {
  border-color: #c2d7fa;
  border-left: 3px solid var(--accent);
}

.role-gateway {
  border-color: #c2d7fa;
  border-top: 2.5px solid var(--accent);
}

.role-registry {
  border-color: #c2d7fa;
  border-top: 2.5px solid var(--accent-ink);
}

.role-topic {
  border-color: #bae6fd;
  border-top: 2.5px solid var(--accent-cyan);
}

.role-topic.state-offline {
  border-style: dashed;
  border-color: var(--line-stroke);
  background: var(--bg-subtle);
  box-shadow: none;
  opacity: 0.82;
}

.role-rpc.state-online {
  border-color: #b7e1cd;
  border-top: 2.5px solid var(--status-ok);
}

.role-rpc.state-slow {
  border-color: #fde293;
  border-top: 2.5px solid #c57600;
  background: #fffdf5;
}

.role-rpc.state-failing {
  border-color: #f6aea9;
  border-top: 2.5px solid var(--status-err);
  background: #fff9f9;
}

.role-rpc.state-offline {
  border-style: dashed;
  border-color: var(--line-stroke);
  background: var(--bg-subtle);
  box-shadow: none;
  opacity: 0.8;
}

.role-client.state-online {
  border-color: #bae6fd;
  border-top: 2.5px solid var(--accent-cyan);
}

.role-client.state-offline {
  border-style: dashed;
  border-color: var(--line-stroke);
  background: var(--bg-subtle);
  box-shadow: none;
  opacity: 0.76;
}

.topo-card-head {
  display: flex;
  align-items: center;
  gap: 0.375rem;
  margin-block-end: 0.25rem;
}

.topo-dot {
  width: 0.5rem;
  height: 0.5rem;
  border-radius: 50%;
  flex-shrink: 0;
}

.dot-online {
  background: var(--status-ok);
  box-shadow: 0 0 0 2.5px rgba(19, 115, 51, 0.16);
}

.dot-slow {
  background: #c57600;
  box-shadow: 0 0 0 2.5px rgba(197, 118, 0, 0.2);
}

.dot-failing {
  background: var(--status-err);
  box-shadow: 0 0 0 2.5px rgba(179, 38, 30, 0.18);
}

.dot-offline {
  background: var(--border-control);
}

.topo-title {
  font-size: 0.84375rem;
  font-weight: 600;
  color: var(--text-primary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  flex: 1;
}

.topo-badge {
  font-size: 0.75rem;
  font-weight: 600;
  padding: 0.0625rem 0.4375rem;
  border-radius: 999px;
  flex-shrink: 0;
}

.badge-online {
  background: var(--status-ok-bg);
  color: var(--status-ok);
}

.badge-slow {
  background: var(--status-warn-bg);
  color: var(--status-warn);
}

.badge-failing {
  background: var(--status-err-bg);
  color: var(--status-err);
}

.badge-offline {
  background: var(--status-idle-bg);
  color: var(--status-idle);
}

.topo-addr {
  font-size: 0.75rem;
  color: var(--text-secondary);
}

.topo-meta {
  font-size: 0.75rem;
  color: var(--text-muted);
  margin-block-start: 0.3125rem;
  padding-block-start: 0.3125rem;
  border-block-start: 1px dashed var(--border-hairline);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.topo-handle {
  width: 6px !important;
  height: 6px !important;
  background: var(--border-control) !important;
  border: 1.5px solid #ffffff !important;
}

.topo-handle-ghost {
  opacity: 0 !important;
  pointer-events: none;
}
</style>
