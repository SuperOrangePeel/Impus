#pragma once

#include "config.h"
#include "impus.grpc.pb.h"
#include "logging.h"
#include "thread_pool.h"
#include "websocket_utils.h"

#include <muduo/net/Buffer.h>
#include <muduo/net/EventLoop.h>
#include <muduo/net/TcpConnection.h>
#include <muduo/net/TcpServer.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace impus {

using muduo::net::Buffer;
using muduo::net::EventLoop;
using muduo::net::TcpConnectionPtr;
using muduo::net::TcpServer;

// 单条 WebSocket 连接的共享状态对象（通过 shared_ptr 挂载到 muduo TcpConnection 上）。
// 使用原子字段存放状态与心跳时间，彻底消除主线程 HeartbeatTick 与 IO 线程 OnMessage
// 并发读写 std::any 导致的数据竞争（UB）。
struct ConnState {
  enum State : int {
    kHandshake = 0,       // 等待 HTTP Upgrade 握手请求
    kAuthenticating = 1,  // 已发出异步 VerifyToken，阻止客户端在鉴权完成前重入握手
    kOpen = 2,            // 握手完成，正常收发 WebSocket 帧
  };

  std::atomic<int> state{kHandshake};
  std::atomic<int64_t> user_id{0};
  std::atomic<int64_t> last_pong_ms{0};
  std::string conn_id;  // 全局唯一连接标识：<comet_id>:<自增序号>
};

// CometServer 是 Impus 的长连接接入网关：
//   - 基于 Muduo one-loop-per-thread 管理海量 WebSocket 连接（RFC 6455 握手/帧解析/心跳）
//   - 通过多路 gRPC 双向流（支持断线自动重连）或异步线程池与 Logic 通信
//   - 维护本机 user_conns_ / room_users_ / user_rooms_ 映射表，供 Job 经 gRPC 精准下行推送
class CometServer {
 public:
  CometServer(EventLoop* loop, const Config& cfg);
  ~CometServer();

  void SetThreadNum(int thread_num);
  void Start();
  void Stop();

  // 供 CometServiceImpl 调用：向本机在线目标推送单聊、房间或全员广播消息
  void PushToUsers(const ChatMessage& msg, const std::vector<int64_t>& user_ids);
  void PushToRoom(const ChatMessage& msg, int64_t room_id);
  void PushToAll(const ChatMessage& msg);

 private:
  void OnConnection(const TcpConnectionPtr& conn);
  void OnMessage(const TcpConnectionPtr& conn, Buffer* buf, muduo::Timestamp);

  void HandleHandshake(const TcpConnectionPtr& conn,
                       Buffer* buf,
                       const std::shared_ptr<ConnState>& state);
  void HandleWebSocketFrame(const TcpConnectionPtr& conn,
                            Buffer* buf,
                            const std::shared_ptr<ConnState>& state);
  void OnTextMessage(const TcpConnectionPtr& conn,
                     const std::shared_ptr<ConnState>& state,
                     const std::string& payload);

  std::string ParseTokenFromHandshake(const std::string& req);
  void NotifyUserOffline(int64_t user_id, const std::string& conn_id);

  // 房间成员双向索引维护：支持断连时自动清理房间人数，杜绝僵尸在线数泄漏
  void AddUserToRoom(int64_t room_id, int64_t user_id);
  void RemoveUserFromRoom(int64_t room_id, int64_t user_id);
  void NotifyRoomJoin(int64_t room_id, int64_t user_id);
  void NotifyRoomLeave(int64_t room_id, int64_t user_id);

  void HeartbeatTick();

  // 多路 gRPC 双向流（含断线退避重连与失效回调清理）
  struct PendingRequest {
    StreamMessage msg;
    std::function<void(const StreamResponse&)> callback;
  };

  struct StreamState {
    std::mutex stream_mu;
    std::unique_ptr<grpc::ClientContext> ctx;
    std::unique_ptr<grpc::ClientReaderWriter<StreamMessage, StreamResponse>> stream;
    std::atomic<bool> broken{false};
    std::thread writer_thread;  // 负责从队列取请求写入 gRPC 双向流
    std::thread reader_thread;  // 负责从 gRPC 双向流读取响应并触发回调
    std::queue<PendingRequest> send_queue;
    std::mutex send_queue_mutex;
    std::condition_variable send_queue_cv;
  };

  void InitStreams();
  bool OpenStreamLocked(StreamState* state);
  void ReconnectStream(int stream_idx);
  void StreamWriterLoop(int stream_idx);
  void StreamReaderLoop(int stream_idx);
  void SendToStream(StreamMessage msg,
                    std::function<void(const StreamResponse&)> callback);
  void FailPendingCallbacksForStream(int stream_idx);
  uint64_t NextRequestId();

  TcpServer server_;
  // user_id -> 该用户在本机建立的所有 WebSocket 连接（支持多端/多标签页）
  std::unordered_map<int64_t, std::set<TcpConnectionPtr>> user_conns_;
  // room_id -> 本机位于该房间内的 user_id 集合
  std::unordered_map<int64_t, std::set<int64_t>> room_users_;
  // user_id -> 该用户在本机加入的所有 room_id 反向索引（用于连接断开时完整清理）
  std::unordered_map<int64_t, std::set<int64_t>> user_rooms_;
  mutable std::mutex conns_mu_;

  std::shared_ptr<grpc::Channel> channel_;
  std::unique_ptr<impus::LogicService::Stub> logic_stub_;
  std::string comet_id_;
  ThreadPool grpc_pool_;

  bool use_stream_{false};
  int stream_count_{1};
  std::vector<std::unique_ptr<StreamState>> streams_;
  std::atomic<bool> stream_running_{false};
  std::atomic<bool> stopped_{false};

  struct CallbackEntry {
    int stream_idx{0};
    std::function<void(const StreamResponse&)> fn;
  };
  std::unordered_map<std::string, CallbackEntry> pending_callbacks_;
  std::mutex callbacks_mutex_;

  std::atomic<uint64_t> request_id_counter_{0};
  std::atomic<uint64_t> conn_id_counter_{0};
};

}  // namespace impus
