-- 主题表
CREATE TABLE IF NOT EXISTS topics (
    id INT AUTO_INCREMENT PRIMARY KEY,
    topic_name VARCHAR(128) NOT NULL UNIQUE,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    deleted_at TIMESTAMP NULL DEFAULT NULL,
    INDEX idx_topic_name (topic_name),
    INDEX idx_deleted (deleted_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='主题列表';

-- 主题消息表
CREATE TABLE IF NOT EXISTS topic_messages (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    topic_name VARCHAR(128) NOT NULL,
    message_body TEXT NOT NULL,
    publisher_info VARCHAR(256) DEFAULT 'unknown',
    published_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_topic_time (topic_name, published_at DESC),
    INDEX idx_published_at (published_at DESC)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='主题消息记录';

-- 订阅关系表
CREATE TABLE IF NOT EXISTS topic_subscriptions (
    id INT AUTO_INCREMENT PRIMARY KEY,
    topic_name VARCHAR(128) NOT NULL,
    subscriber_info VARCHAR(256) NOT NULL,
    subscribed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    unsubscribed_at TIMESTAMP NULL DEFAULT NULL,
    INDEX idx_topic_subscriber (topic_name, subscriber_info),
    INDEX idx_subscribed (subscribed_at DESC)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='主题订阅记录';

-- 主题操作事件表
CREATE TABLE IF NOT EXISTS topic_events (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    topic_name VARCHAR(128) NOT NULL,
    event_type VARCHAR(32) NOT NULL,
    event_data TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    INDEX idx_topic_time (topic_name, created_at DESC),
    INDEX idx_created (created_at DESC)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='主题操作事件流';
