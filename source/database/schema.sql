-- 持久化仅保存历史状态；服务发现仅查询当前进程中存活的注册连接。
-- 注册中心每次启动会将旧进程留下的 online 状态重置为 offline。
CREATE TABLE IF NOT EXISTS service_providers (
    service_name VARCHAR(128) NOT NULL,
    host_ip VARCHAR(45) NOT NULL,
    host_port INT UNSIGNED NOT NULL,
    status ENUM('online', 'offline') NOT NULL DEFAULT 'offline',
    register_time TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    last_heartbeat TIMESTAMP NULL DEFAULT NULL,
    updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
    PRIMARY KEY (service_name, host_ip, host_port),
    INDEX idx_status (status),
    INDEX idx_updated (updated_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
