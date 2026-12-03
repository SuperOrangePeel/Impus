#pragma once

#include "config.h"
#include "conversation_store.h"
#include "group_dao.h"
#include "kafka_producer.h"
#include "redis_store.h"
#include "user_dao.h"

#include "impus.grpc.pb.h"

#include <grpcpp/grpcpp.h>

#include <atomic>
#include <cstdint>

namespace impus {

// LogicServiceImpl 实现 Logic 层核心 gRPC 接口：
//   - VerifyToken：校验用户登录 Token 并在 Redis 注册多端连接路由
//   - HandleUpstreamMessage：单聊/聊天室/弹幕路由解析、原子滑动窗口限流、会话递增序号生成、Kafka 按 Comet 分发
//   - MessageStream：高吞吐 gRPC 双向流通道，复用单条长连接处理各类上行控制与业务消息
class LogicServiceImpl final : public impus::LogicService::Service {
 public:
  LogicServiceImpl(ConversationStore* store,
                   GroupMemberDao* group_member_dao,
                   UserDao* user_dao,
                   KafkaProducer* producer,
                   KafkaProducer* broadcast_producer,
                   RedisStore* redis_store,
                   const Config& cfg);

  ::grpc::Status VerifyToken(::grpc::ServerContext* context,
                             const ::impus::VerifyTokenRequest* request,
                             ::impus::VerifyTokenReply* response) override;

  ::grpc::Status SendUpstreamMessage(
      ::grpc::ServerContext* context,
      const ::impus::UpstreamMessageRequest* request,
      ::impus::UpstreamMessageReply* response) override;

  ::grpc::Status UserOffline(::grpc::ServerContext* context,
                             const ::impus::UserOfflineRequest* request,
                             ::impus::SimpleReply* response) override;

  ::grpc::Status ReportRoomJoin(::grpc::ServerContext* context,
                                const ::impus::RoomReportRequest* request,
                                ::impus::SimpleReply* response) override;

  ::grpc::Status ReportRoomLeave(::grpc::ServerContext* context,
                                 const ::impus::RoomReportRequest* request,
                                 ::impus::SimpleReply* response) override;

  ::grpc::Status Broadcast(::grpc::ServerContext* context,
                           const ::impus::BroadcastRequest* request,
                           ::impus::BroadcastReply* response) override;

  ::grpc::Status MessageStream(
      ::grpc::ServerContext* context,
      ::grpc::ServerReaderWriter<::impus::StreamResponse,
                                 ::impus::StreamMessage>* stream) override;

  // Prometheus 指标读取接口
  uint64_t UpstreamMessagesTotal() const {
    return upstream_messages_total_.load(std::memory_order_relaxed);
  }
  uint64_t RateLimitedTotal() const {
    return rate_limited_total_.load(std::memory_order_relaxed);
  }
  uint64_t BroadcastTasksTotal() const {
    return broadcast_tasks_total_.load(std::memory_order_relaxed);
  }

 private:
  void HandleUpstreamMessage(const ::impus::UpstreamMessageRequest& request,
                             ::impus::UpstreamMessageReply* response);
  void HandleUserOffline(const ::impus::UserOfflineRequest& request,
                         ::impus::SimpleReply* response);
  void HandleRoomJoin(const ::impus::RoomReportRequest& request,
                      ::impus::SimpleReply* response);
  void HandleRoomLeave(const ::impus::RoomReportRequest& request,
                       ::impus::SimpleReply* response);
  void SetError(ErrorInfo* e, int code, const std::string& msg);

  ConversationStore* store_;
  GroupMemberDao* group_member_dao_;
  UserDao* user_dao_;
  KafkaProducer* producer_;
  KafkaProducer* broadcast_producer_;
  RedisStore* redis_store_;
  Config cfg_;

  std::atomic<uint64_t> upstream_messages_total_{0};
  std::atomic<uint64_t> rate_limited_total_{0};
  std::atomic<uint64_t> broadcast_tasks_total_{0};
};

}  // namespace impus
