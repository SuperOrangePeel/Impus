-- Impus 分布式消息推送系统数据库初始化脚本（支持幂等重复执行）
CREATE DATABASE IF NOT EXISTS `impus`
  DEFAULT CHARACTER SET utf8mb4
  COLLATE utf8mb4_unicode_ci;

USE `impus`;

-- 用户表（password_hash 存储 sha256$<salt>$<hash> 服务端加盐哈希）
CREATE TABLE IF NOT EXISTS `user` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `account` VARCHAR(64) NOT NULL,
  `name` VARCHAR(64) NOT NULL DEFAULT '',
  `password_hash` VARCHAR(128) NOT NULL,
  `created_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_account` (`account`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 会话元信息表（单聊 / 群聊 / 聊天室）
CREATE TABLE IF NOT EXISTS `session` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `session_id` VARCHAR(128) NOT NULL,
  `type` TINYINT NOT NULL DEFAULT 0,          -- 0=single, 1=group, 2=chatroom
  `user1_id` BIGINT DEFAULT 0,
  `user2_id` BIGINT DEFAULT 0,
  `group_id` BIGINT DEFAULT 0,
  `last_msg_seq` BIGINT NOT NULL DEFAULT 0,
  `created_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_session_id` (`session_id`),
  KEY `idx_user1` (`user1_id`),
  KEY `idx_user2` (`user2_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 消息流水表（以 (session_id, msg_seq) 唯一索引保证 Kafka 重复投递时的幂等写入）
CREATE TABLE IF NOT EXISTS `message` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `session_id` VARCHAR(128) NOT NULL,
  `msg_seq` BIGINT NOT NULL,
  `sender_id` BIGINT NOT NULL,
  `msg_type` VARCHAR(32) NOT NULL DEFAULT 'text',
  `content_json` TEXT NOT NULL,
  `timestamp_ms` BIGINT NOT NULL,
  `client_msg_id` VARCHAR(128) NOT NULL DEFAULT '',
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_session_seq` (`session_id`, `msg_seq`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 用户会话已读游标表（用于精确计算离线未读消息数）
CREATE TABLE IF NOT EXISTS `user_session_state` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `user_id` BIGINT NOT NULL,
  `session_id` VARCHAR(128) NOT NULL,
  `read_seq` BIGINT NOT NULL DEFAULT 0,
  `last_visit_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_user_session` (`user_id`, `session_id`),
  KEY `idx_session` (`session_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 群组 / 聊天室 / 弹幕房信息表
CREATE TABLE IF NOT EXISTS `im_group` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `name` VARCHAR(128) NOT NULL,
  `owner_id` BIGINT NOT NULL,
  `group_type` TINYINT NOT NULL DEFAULT 0,    -- 0=normal_group, 1=chatroom, 2=danmaku_room
  `created_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  KEY `idx_owner` (`owner_id`),
  KEY `idx_type_id` (`group_type`, `id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 群成员关系表
CREATE TABLE IF NOT EXISTS `group_member` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `group_id` BIGINT NOT NULL,
  `user_id` BIGINT NOT NULL,
  `role` TINYINT NOT NULL DEFAULT 0,          -- 0=member, 1=admin, 2=owner
  `join_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_group_user` (`group_id`, `user_id`),
  KEY `idx_user` (`user_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 视频弹幕表（按 video_id + timeline_ms 复合索引支持播放进度区间拉取）
CREATE TABLE IF NOT EXISTS `video_danmaku` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `video_id` VARCHAR(128) NOT NULL,
  `timeline_ms` BIGINT NOT NULL,
  `sender_id` BIGINT NOT NULL,
  `content_json` TEXT NOT NULL,
  `timestamp_ms` BIGINT NOT NULL,
  PRIMARY KEY (`id`),
  KEY `idx_video_timeline` (`video_id`, `timeline_ms`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- 系统广播记录表
CREATE TABLE IF NOT EXISTS `broadcast` (
  `id` BIGINT NOT NULL AUTO_INCREMENT,
  `task_id` VARCHAR(128) NOT NULL,
  `title` VARCHAR(256) DEFAULT '',
  `scope` VARCHAR(64) DEFAULT 'all',
  `group_id` BIGINT DEFAULT 0,
  `content_json` TEXT NOT NULL,
  `created_at` TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (`id`),
  UNIQUE KEY `uk_task_id` (`task_id`),
  KEY `idx_group` (`group_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
