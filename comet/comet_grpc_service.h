#pragma once

#include "comet_server.h"

#include "impus.grpc.pb.h"

#include <grpcpp/grpcpp.h>

namespace impus {

// CometService 的实现：被 job 通过 gRPC 调用，将下行消息推送到本机连接
class CometServiceImpl final : public impus::CometService::Service {
 public:
  explicit CometServiceImpl(CometServer* server);

  ::grpc::Status PushToComet(
      ::grpc::ServerContext* context,
      const ::impus::PushToCometRequest* request,
      ::impus::PushToCometReply* response) override;

  // 客户端流：Job持续推送消息
  ::grpc::Status PushStream(
      ::grpc::ServerContext* context,
      ::grpc::ServerReader<::impus::PushToCometRequest>* reader,
      ::impus::PushStreamReply* response) override;

 private:
  // 处理单条推送请求的内部方法
  void ProcessPushRequest(const ::impus::PushToCometRequest& request);
  CometServer* server_;
};

}  // namespace impus



