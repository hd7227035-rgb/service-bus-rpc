-- 扩展毕设核心表（配合原有 9 张表，总计 11 张表）
-- 10. 高并发压测与自适应选路对照实验记录表
CREATE TABLE IF NOT EXISTS benchmark_experiments (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    experiment_name VARCHAR(128) NOT NULL DEFAULT '',
    method_name VARCHAR(128) NOT NULL,
    call_type ENUM('sync','future','callback') NOT NULL DEFAULT 'sync',
    routing_strategy ENUM('round_robin','random','least_used','adaptive') NOT NULL,
    concurrency INT UNSIGNED NOT NULL,
    total_requests INT UNSIGNED NOT NULL,
    succeeded_requests INT UNSIGNED NOT NULL,
    failed_requests INT UNSIGNED NOT NULL,
    qps DOUBLE NOT NULL,
    avg_ms DOUBLE NOT NULL,
    min_ms DOUBLE NOT NULL,
    max_ms DOUBLE NOT NULL,
    p50_ms DOUBLE NOT NULL,
    p90_ms DOUBLE NOT NULL,
    p95_ms DOUBLE NOT NULL,
    p99_ms DOUBLE NOT NULL,
    distribution_json JSON NULL,
    created_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
    INDEX idx_bench_created (id),
    INDEX idx_bench_strategy (routing_strategy, id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='高并发压测与对照实验报告';

-- 11. 客户端自适应选路五项调用反馈快照表
CREATE TABLE IF NOT EXISTS routing_feedback_snapshots (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
    method_name VARCHAR(128) NOT NULL,
    host_ip VARCHAR(45) NOT NULL,
    host_port INT UNSIGNED NOT NULL,
    avg_latency_ms DOUBLE NOT NULL,
    failure_rate DOUBLE NOT NULL,
    consecutive_failures INT UNSIGNED NOT NULL,
    inflight_count INT UNSIGNED NOT NULL,
    node_state ENUM('healthy','pending_probe','cooling_down','probing') NOT NULL DEFAULT 'healthy',
    total_calls BIGINT UNSIGNED NOT NULL DEFAULT 0,
    last_feedback_age_ms BIGINT NOT NULL DEFAULT -1,
    captured_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
    INDEX idx_feedback_method_time (method_name, id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='自适应选路节点反馈状态快照';
