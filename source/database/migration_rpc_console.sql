-- 在 service_bus_rpc 库内执行；先备份库。现有 service_providers 数据不删除。
-- 此文件只执行一次，生产运行账号无需 DDL 权限。
CREATE TABLE rpc_methods (
  method_name VARCHAR(128) NOT NULL PRIMARY KEY,
  description VARCHAR(255) NOT NULL DEFAULT '',
  parameter_schema JSON NULL,
  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

INSERT INTO rpc_methods(method_name)
SELECT DISTINCT service_name FROM service_providers;

ALTER TABLE service_providers
  ADD CONSTRAINT fk_provider_method FOREIGN KEY(service_name)
  REFERENCES rpc_methods(method_name) ON UPDATE CASCADE ON DELETE RESTRICT;

CREATE TABLE rpc_parameters (
  method_name VARCHAR(128) NOT NULL,
  param_name VARCHAR(128) NOT NULL,
  position_no INT UNSIGNED NOT NULL,
  value_type ENUM('bool','integer','number','string','array','object') NOT NULL,
  PRIMARY KEY(method_name, param_name),
  UNIQUE KEY uq_method_position(method_name, position_no),
  CONSTRAINT fk_parameter_method FOREIGN KEY(method_name)
    REFERENCES rpc_methods(method_name) ON UPDATE CASCADE ON DELETE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE rpc_call_records (
  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
  method_name VARCHAR(128) NOT NULL,
  call_type ENUM('sync','future','callback') NOT NULL,
  host_ip VARCHAR(45) NULL,
  host_port INT UNSIGNED NULL,
  success BOOLEAN NOT NULL,
  duration_ms DOUBLE NOT NULL,
  error_summary VARCHAR(255) NOT NULL DEFAULT '',
  created_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
  INDEX idx_created(id),
  CONSTRAINT fk_call_method FOREIGN KEY(method_name)
    REFERENCES rpc_methods(method_name) ON UPDATE CASCADE ON DELETE RESTRICT,
  CONSTRAINT fk_call_provider FOREIGN KEY(method_name, host_ip, host_port)
    REFERENCES service_providers(service_name, host_ip, host_port)
    ON UPDATE CASCADE ON DELETE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 每次提供者首次上线及最终下线都追加一条事件，供监控台回放节点变动。
CREATE TABLE provider_events (
  id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
  method_name VARCHAR(128) NOT NULL,
  host_ip VARCHAR(45) NOT NULL,
  host_port INT UNSIGNED NOT NULL,
  event_type ENUM('online','offline') NOT NULL,
  occurred_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
  INDEX idx_provider_events_time(id),
  CONSTRAINT fk_event_provider FOREIGN KEY(method_name, host_ip, host_port)
    REFERENCES service_providers(service_name, host_ip, host_port)
    ON UPDATE CASCADE ON DELETE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 主题/消息表待发布订阅功能真正落地时建立，不提前建空表凑数。
