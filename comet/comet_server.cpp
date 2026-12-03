#include "comet_server.h"

#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <vector>

namespace impus {

namespace {

// 单帧最大允许负载（1 MiB），防御恶意超大 WebSocket 帧触发内存耗尽（OOM DoS）
constexpr uint64_t kMaxFramePayloadBytes = 1024 * 1024;
// 内部 RPC 超时上限（秒），防止 Logic 异常时拖死 Comet 线程池
constexpr int kRpcTimeoutSeconds = 3;

int64_t SteadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t SystemNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// 大小写不敏感提取 HTTP 请求头（遵循 RFC 7230，兼容代理转小写 Header 的场景）
bool ExtractHeader(const std::string& req,
                   const std::string& header_name,
                   std::string* value) {
  if (!value || header_name.empty()) return false;

  std::string lower_req;
  lower_req.resize(req.size());
  std::transform(req.begin(), req.end(), lower_req.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  std::string lower_key;
  lower_key.resize(header_name.size() + 1);
  std::transform(header_name.begin(), header_name.end(), lower_key.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  lower_key.back() = ':';

  size_t search_pos = 0;
  while (true) {
    size_t pos = lower_req.find(lower_key, search_pos);
    if (pos == std::string::npos) return false;
    // 确保命中行首，避免匹配到某个 Header 名称的子串
    if (pos > 0 && req[pos - 1] != '\n') {
      search_pos = pos + 1;
      continue;
    }
    pos += lower_key.size();
    while (pos < req.size() && (req[pos] == ' ' || req[pos] == '\t')) {
      ++pos;
    }
    size_t end = req.find("\r\n", pos);
    if (end == std::string::npos) end = req.size();
    size_t trimmed_end = end;
    while (trimmed_end > pos &&
           (req[trimmed_end - 1] == ' ' || req[trimmed_end - 1] == '\t' ||
            req[trimmed_end - 1] == '\r' || req[trimmed_end - 1] == '\n')) {
      --trimmed_end;
    }
    *value = req.substr(pos, trimmed_end - pos);
    return !value->empty();
  }
}

std::string Base64Encode(const unsigned char* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
      "abcdefghijklmnopqrstuvwxyz"
      "0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);

  size_t i = 0;
  while (i + 2 < len) {
    unsigned int n = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    out.push_back(kTable[(n >> 18) & 0x3F]);
    out.push_back(kTable[(n >> 12) & 0x3F]);
    out.push_back(kTable[(n >> 6) & 0x3F]);
    out.push_back(kTable[n & 0x3F]);
    i += 3;
  }

  if (i < len) {
    unsigned int n = data[i] << 16;
    if (i + 1 < len) n |= (data[i + 1] << 8);
    out.push_back(kTable[(n >> 18) & 0x3F]);
    out.push_back(kTable[(n >> 12) & 0x3F]);
    if (i + 1 < len) {
      out.push_back(kTable[(n >> 6) & 0x3F]);
      out.push_back('=');
    } else {
      out.push_back('=');
      out.push_back('=');
    }
  }
  return out;
}

inline uint32_t RotL(uint32_t value, unsigned int bits) {
  return (value << bits) | (value >> (32 - bits));
}

void SHA1Transform(uint32_t state[5], const unsigned char block[64]) {
  uint32_t w[80];
  for (int i = 0; i < 16; ++i) {
    w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
           (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
           (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
           (static_cast<uint32_t>(block[i * 4 + 3]));
  }
  for (int i = 16; i < 80; ++i) {
    w[i] = RotL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  }

  uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
  for (int i = 0; i < 80; ++i) {
    uint32_t f, k;
    if (i < 20) {
      f = (b & c) | ((~b) & d);
      k = 0x5A827999;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDC;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6;
    }
    uint32_t temp = RotL(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = RotL(b, 30);
    b = a;
    a = temp;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
}

std::array<unsigned char, 20> SHA1(const std::string& data) {
  uint32_t state[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  std::vector<unsigned char> msg(data.begin(), data.end());
  uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8;

  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) msg.push_back(0x00);
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<unsigned char>((bit_len >> (8 * i)) & 0xFF));
  }
  for (size_t offset = 0; offset < msg.size(); offset += 64) {
    SHA1Transform(state, &msg[offset]);
  }

  std::array<unsigned char, 20> digest{};
  for (int i = 0; i < 5; ++i) {
    digest[i * 4] = static_cast<unsigned char>((state[i] >> 24) & 0xFF);
    digest[i * 4 + 1] = static_cast<unsigned char>((state[i] >> 16) & 0xFF);
    digest[i * 4 + 2] = static_cast<unsigned char>((state[i] >> 8) & 0xFF);
    digest[i * 4 + 3] = static_cast<unsigned char>(state[i] & 0xFF);
  }
  return digest;
}

std::string ComputeWebSocketAccept(const std::string& key) {
  static constexpr char kGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  auto sha1 = SHA1(key + kGuid);
  return Base64Encode(sha1.data(), sha1.size());
}

std::string BuildAckJson(const ChatMessage& msg) {
  nlohmann::json ack = {
      {"type", "ack"},
      {"msg_id", msg.msg_id()},
      {"msg_seq", msg.msg_seq()},
  };
  if (!msg.client_msg_id().empty()) {
    ack["client_msg_id"] = msg.client_msg_id();
  }
  return ack.dump();
}

std::string BuildErrorJson(const std::string& message) {
  nlohmann::json err = {{"type", "error"}, {"message", message}};
  return err.dump();
}

}  // namespace

CometServer::CometServer(EventLoop* loop, const Config& cfg)
    : server_(loop,
              muduo::net::InetAddress(static_cast<uint16_t>(cfg.listen_port)),
              "CometServer"),
      comet_id_(cfg.comet_id),
      grpc_pool_(cfg.comet_grpc_pool_size > 0 ? cfg.comet_grpc_pool_size : 4,
                 "comet_grpc_pool",
                 cfg.max_queue_size),
      use_stream_(cfg.use_grpc_stream),
      stream_count_(cfg.grpc_stream_count > 0 ? cfg.grpc_stream_count : 1) {
  channel_ = grpc::CreateChannel(cfg.logic_grpc_target,
                                 grpc::InsecureChannelCredentials());
  logic_stub_ = impus::LogicService::NewStub(channel_);

  server_.setConnectionCallback(
      std::bind(&CometServer::OnConnection, this, std::placeholders::_1));
  server_.setMessageCallback(
      std::bind(&CometServer::OnMessage, this,
                std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
}

CometServer::~CometServer() {
  Stop();
}

void CometServer::SetThreadNum(int thread_num) {
  if (thread_num < 1) thread_num = 1;
  server_.setThreadNum(thread_num);
}

void CometServer::Start() {
  grpc_pool_.Start();

  if (use_stream_) {
    InitStreams();
  }

  // 每 30 秒发送 WebSocket Ping，超过 60 秒未收到 Pong 的僵尸连接自动断开
  server_.getLoop()->runEvery(30.0, [this]() { HeartbeatTick(); });
  server_.start();
}

void CometServer::Stop() {
  if (stopped_.exchange(true)) return;

  stream_running_.store(false);
  for (auto& state : streams_) {
    if (!state) continue;
    state->send_queue_cv.notify_all();
    {
      std::lock_guard<std::mutex> lock(state->stream_mu);
      if (state->ctx) {
        state->ctx->TryCancel();
      }
    }
  }
  for (auto& state : streams_) {
    if (!state) continue;
    if (state->writer_thread.joinable()) state->writer_thread.join();
    if (state->reader_thread.joinable()) state->reader_thread.join();
  }
  streams_.clear();
  grpc_pool_.Stop();
}

uint64_t CometServer::NextRequestId() {
  return request_id_counter_.fetch_add(1, std::memory_order_relaxed);
}

bool CometServer::OpenStreamLocked(StreamState* state) {
  if (!logic_stub_ || !state) return false;
  state->ctx = std::make_unique<grpc::ClientContext>();
  state->stream = logic_stub_->MessageStream(state->ctx.get());
  if (!state->stream) {
    state->ctx.reset();
    return false;
  }
  state->broken.store(false);
  return true;
}

void CometServer::InitStreams() {
  streams_.resize(stream_count_);
  for (int i = 0; i < stream_count_; ++i) {
    streams_[i] = std::make_unique<StreamState>();
    std::lock_guard<std::mutex> lock(streams_[i]->stream_mu);
    if (!OpenStreamLocked(streams_[i].get())) {
      LogWarn("Initial gRPC stream " + std::to_string(i) +
              " unavailable, will retry automatically");
      streams_[i]->broken.store(true);
    }
  }

  stream_running_.store(true);
  for (int i = 0; i < stream_count_; ++i) {
    streams_[i]->writer_thread = std::thread(&CometServer::StreamWriterLoop, this, i);
    streams_[i]->reader_thread = std::thread(&CometServer::StreamReaderLoop, this, i);
  }
  LogInfo("gRPC bidirectional streams initialized, count=" + std::to_string(stream_count_));
}

void CometServer::FailPendingCallbacksForStream(int stream_idx) {
  std::vector<std::function<void(const StreamResponse&)>> failed;
  {
    std::lock_guard<std::mutex> lock(callbacks_mutex_);
    for (auto it = pending_callbacks_.begin(); it != pending_callbacks_.end(); ) {
      if (it->second.stream_idx == stream_idx) {
        if (it->second.fn) failed.push_back(std::move(it->second.fn));
        it = pending_callbacks_.erase(it);
      } else {
        ++it;
      }
    }
  }
  StreamResponse err_resp;
  err_resp.mutable_error()->set_code(503);
  err_resp.mutable_error()->set_message("logic stream disconnected");
  for (auto& fn : failed) {
    fn(err_resp);
  }
}

void CometServer::ReconnectStream(int stream_idx) {
  auto& state = streams_[stream_idx];
  if (!state) return;

  FailPendingCallbacksForStream(stream_idx);

  int backoff_ms = 200;
  while (stream_running_.load()) {
    {
      std::lock_guard<std::mutex> lock(state->stream_mu);
      if (!state->broken.load() && state->stream) {
        return;
      }
      if (state->ctx) {
        state->ctx->TryCancel();
      }
      state->stream.reset();
      state->ctx.reset();
      if (OpenStreamLocked(state.get())) {
        LogInfo("Reconnected gRPC bidirectional stream " + std::to_string(stream_idx));
        return;
      }
    }
    LogWarn("Reconnect gRPC stream " + std::to_string(stream_idx) +
            " failed, retrying in " + std::to_string(backoff_ms) + "ms");
    std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
    backoff_ms = std::min(backoff_ms * 2, 3200);
  }
}

void CometServer::StreamWriterLoop(int stream_idx) {
  auto& state = streams_[stream_idx];
  if (!state) return;

  while (stream_running_.load()) {
    PendingRequest req;
    {
      std::unique_lock<std::mutex> lock(state->send_queue_mutex);
      state->send_queue_cv.wait(lock, [&state, this]() {
        return !state->send_queue.empty() || !stream_running_.load();
      });
      if (!stream_running_.load()) break;
      if (state->send_queue.empty()) continue;

      req = std::move(state->send_queue.front());
      state->send_queue.pop();
    }

    if (state->broken.load()) {
      ReconnectStream(stream_idx);
      if (!stream_running_.load()) break;
    }

    if (req.callback) {
      std::lock_guard<std::mutex> lock(callbacks_mutex_);
      pending_callbacks_[req.msg.request_id()] = {stream_idx, std::move(req.callback)};
    }

    bool wrote = false;
    {
      std::lock_guard<std::mutex> lock(state->stream_mu);
      if (state->stream && !state->broken.load()) {
        wrote = state->stream->Write(req.msg);
      }
    }

    if (!wrote) {
      LogError("Stream " + std::to_string(stream_idx) +
               " write failed, marking broken for reconnect");
      state->broken.store(true);
      ReconnectStream(stream_idx);
    }
  }
}

void CometServer::StreamReaderLoop(int stream_idx) {
  auto& state = streams_[stream_idx];
  if (!state) return;

  while (stream_running_.load()) {
    grpc::ClientReaderWriter<StreamMessage, StreamResponse>* raw_stream = nullptr;
    {
      std::lock_guard<std::mutex> lock(state->stream_mu);
      if (!state->broken.load() && state->stream) {
        raw_stream = state->stream.get();
      }
    }
    if (!raw_stream) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }

    StreamResponse resp;
    while (stream_running_.load() && raw_stream->Read(&resp)) {
      std::function<void(const StreamResponse&)> callback;
      {
        std::lock_guard<std::mutex> lock(callbacks_mutex_);
        auto it = pending_callbacks_.find(resp.request_id());
        if (it != pending_callbacks_.end()) {
          callback = std::move(it->second.fn);
          pending_callbacks_.erase(it);
        }
      }
      if (callback) {
        callback(resp);
      }
    }

    if (stream_running_.load()) {
      LogWarn("Stream " + std::to_string(stream_idx) +
              " read loop broken, scheduling reconnect");
      state->broken.store(true);
      ReconnectStream(stream_idx);
    }
  }
}

void CometServer::SendToStream(StreamMessage msg,
                               std::function<void(const StreamResponse&)> callback) {
  uint64_t req_id = NextRequestId();
  msg.set_request_id(std::to_string(req_id));

  int stream_idx = static_cast<int>(req_id % static_cast<uint64_t>(stream_count_));
  auto& state = streams_[stream_idx];
  {
    std::lock_guard<std::mutex> lock(state->send_queue_mutex);
    state->send_queue.push({std::move(msg), std::move(callback)});
  }
  state->send_queue_cv.notify_one();
}

void CometServer::PushToUsers(const ChatMessage& msg,
                              const std::vector<int64_t>& user_ids) {
  std::string payload = msg.content_json().empty()
                            ? nlohmann::json({{"msg_id", msg.msg_id()}}).dump()
                            : msg.content_json();
  std::string frame = BuildWebSocketTextFrame(payload);

  std::vector<TcpConnectionPtr> conns;
  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    for (int64_t uid : user_ids) {
      auto it = user_conns_.find(uid);
      if (it == user_conns_.end()) continue;
      for (const auto& c : it->second) {
        conns.push_back(c);
      }
    }
  }
  for (const auto& c : conns) {
    if (c->connected()) {
      c->send(frame);
    }
  }
}

void CometServer::OnConnection(const TcpConnectionPtr& conn) {
  if (conn->connected()) {
    auto state = std::make_shared<ConnState>();
    state->state.store(ConnState::kHandshake);
    state->conn_id = comet_id_ + ":" + std::to_string(conn_id_counter_.fetch_add(1));
    conn->setContext(state);
    LogInfo("New TCP connection from " + conn->peerAddress().toIpPort() +
            " conn_id=" + state->conn_id);
    return;
  }

  int64_t disconnecting_uid = 0;
  std::string disconnecting_conn_id;
  std::vector<int64_t> rooms_to_leave;

  try {
    auto state = std::any_cast<std::shared_ptr<ConnState>>(conn->getContext());
    if (state) {
      disconnecting_conn_id = state->conn_id;
      int64_t uid = state->user_id.load();
      if (uid > 0) {
        disconnecting_uid = uid;
        std::lock_guard<std::mutex> lock(conns_mu_);
        auto it = user_conns_.find(uid);
        if (it != user_conns_.end()) {
          it->second.erase(conn);
          if (it->second.empty()) {
            user_conns_.erase(it);
            // 该用户在本 Comet 的最后一条连接已断开，自动清理其加入的所有房间并上报离开
            auto ur_it = user_rooms_.find(uid);
            if (ur_it != user_rooms_.end()) {
              for (int64_t room_id : ur_it->second) {
                rooms_to_leave.push_back(room_id);
                auto rit = room_users_.find(room_id);
                if (rit != room_users_.end()) {
                  rit->second.erase(uid);
                  if (rit->second.empty()) {
                    room_users_.erase(rit);
                  }
                }
              }
              user_rooms_.erase(ur_it);
            }
          }
        }
      }
    }
  } catch (const std::bad_any_cast&) {
  }

  for (int64_t room_id : rooms_to_leave) {
    NotifyRoomLeave(room_id, disconnecting_uid);
  }
  if (disconnecting_uid > 0) {
    NotifyUserOffline(disconnecting_uid, disconnecting_conn_id);
  }
  LogInfo("Connection closed conn_id=" + disconnecting_conn_id);
}

std::string CometServer::ParseTokenFromHandshake(const std::string& req) {
  auto pos = req.find("GET ");
  if (pos == std::string::npos) return {};
  pos += 4;
  auto end = req.find(' ', pos);
  if (end == std::string::npos) return {};
  std::string path = req.substr(pos, end - pos);
  auto qpos = path.find("token=");
  if (qpos == std::string::npos) return {};
  qpos += 6;
  std::string token = path.substr(qpos);
  auto amp = token.find('&');
  if (amp != std::string::npos) token = token.substr(0, amp);
  return token;
}

void CometServer::HandleHandshake(const TcpConnectionPtr& conn,
                                  Buffer* buf,
                                  const std::shared_ptr<ConnState>& state) {
  const char* crlf2 = "\r\n\r\n";
  const char* data = buf->peek();
  const char* end = static_cast<const char*>(
      memmem(data, buf->readableBytes(), crlf2, 4));
  if (!end) {
    if (buf->readableBytes() > 16 * 1024) {
      conn->shutdown();
    }
    return;
  }
  size_t headerLen = static_cast<size_t>(end - data) + 4;
  std::string req(data, headerLen);

  std::string token = ParseTokenFromHandshake(req);
  if (token.empty()) {
    LogError("No token in WebSocket handshake");
    conn->shutdown();
    return;
  }

  std::string ws_key;
  if (!ExtractHeader(req, "Sec-WebSocket-Key", &ws_key) || ws_key.empty()) {
    LogError("No Sec-WebSocket-Key in WebSocket handshake");
    conn->shutdown();
    return;
  }
  std::string accept_val = ComputeWebSocketAccept(ws_key);
  buf->retrieve(headerLen);

  if (!logic_stub_) {
    LogError("Logic stub not initialized");
    conn->shutdown();
    return;
  }

  int expected = ConnState::kHandshake;
  if (!state->state.compare_exchange_strong(expected, ConnState::kAuthenticating)) {
    return;
  }

  auto* stub = logic_stub_.get();
  std::string comet_id = comet_id_;
  std::string conn_id = state->conn_id;

  grpc_pool_.Submit([this, conn, state, stub, token, comet_id, accept_val, conn_id]() {
    VerifyTokenRequest vreq;
    vreq.set_token(token);
    vreq.set_comet_id(comet_id);
    vreq.set_conn_id(conn_id);
    VerifyTokenReply vrep;
    grpc::ClientContext ctx_rpc;
    ctx_rpc.set_deadline(std::chrono::system_clock::now() +
                         std::chrono::seconds(kRpcTimeoutSeconds));
    auto status = stub->VerifyToken(&ctx_rpc, vreq, &vrep);

    if (!conn->connected()) return;

    if (!status.ok() || vrep.error().code() != 0) {
      std::string msg = status.ok() ? vrep.error().message() : status.error_message();
      LogError("VerifyToken failed: " + msg);
      conn->shutdown();
      return;
    }

    int64_t user_id = vrep.user_id();
    std::string resp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + accept_val + "\r\n\r\n";

    conn->getLoop()->runInLoop([this, conn, state, resp, user_id]() {
      if (!conn->connected()) return;

      conn->send(resp);
      state->user_id.store(user_id);
      state->last_pong_ms.store(SteadyNowMs());
      state->state.store(ConnState::kOpen);

      {
        std::lock_guard<std::mutex> lock(conns_mu_);
        user_conns_[user_id].insert(conn);
      }
      LogInfo("WebSocket handshake done, user_id=" + std::to_string(user_id) +
              " conn_id=" + state->conn_id);
    });
  });
}

void CometServer::HandleWebSocketFrame(const TcpConnectionPtr& conn,
                                       Buffer* buf,
                                       const std::shared_ptr<ConnState>& state) {
  while (buf->readableBytes() >= 2) {
    const unsigned char* data = reinterpret_cast<const unsigned char*>(buf->peek());
    bool fin = (data[0] & 0x80) != 0;
    unsigned char opcode = data[0] & 0x0F;
    bool masked = (data[1] & 0x80) != 0;
    uint64_t payloadLen = data[1] & 0x7F;
    size_t headerLen = 2;

    if (!fin || !masked) {
      conn->shutdown();
      return;
    }
    if (payloadLen == 126) {
      if (buf->readableBytes() < headerLen + 2) return;
      const unsigned char* p = data + headerLen;
      payloadLen = (static_cast<uint64_t>(p[0]) << 8) | p[1];
      headerLen += 2;
    } else if (payloadLen == 127) {
      if (buf->readableBytes() < headerLen + 8) return;
      payloadLen = 0;
      const unsigned char* p = data + headerLen;
      for (int i = 0; i < 8; ++i) {
        payloadLen = (payloadLen << 8) | p[i];
      }
      headerLen += 8;
    }

    if (payloadLen > kMaxFramePayloadBytes) {
      LogWarn("WebSocket frame exceeds max payload limit (" +
              std::to_string(payloadLen) + " bytes), closing connection");
      conn->shutdown();
      return;
    }
    if (buf->readableBytes() < headerLen + 4 + payloadLen) {
      return;
    }

    const unsigned char* mask = data + headerLen;
    headerLen += 4;
    std::string payload(payloadLen, '\0');
    const unsigned char* payloadData = data + headerLen;
    for (uint64_t i = 0; i < payloadLen; ++i) {
      payload[i] = static_cast<char>(payloadData[i] ^ mask[i % 4]);
    }
    buf->retrieve(headerLen + payloadLen);

    if (opcode == 0x8) {
      conn->shutdown();
      return;
    } else if (opcode == 0x9) {
      conn->send(BuildWebSocketPongFrame());
    } else if (opcode == 0xA) {
      state->last_pong_ms.store(SteadyNowMs());
    } else if (opcode == 0x1) {
      OnTextMessage(conn, state, payload);
    }
  }
}

void CometServer::HeartbeatTick() {
  static constexpr int64_t kPongTimeoutMs = 60000;
  int64_t now_ms = SteadyNowMs();
  std::string ping_frame = BuildWebSocketPingFrame();
  std::vector<TcpConnectionPtr> timeout_conns;
  std::vector<TcpConnectionPtr> ping_conns;

  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    for (const auto& [uid, conns] : user_conns_) {
      (void)uid;
      for (const auto& conn : conns) {
        try {
          auto state = std::any_cast<std::shared_ptr<ConnState>>(conn->getContext());
          if (!state || state->state.load() != ConnState::kOpen) continue;
          int64_t last_pong = state->last_pong_ms.load();
          if (last_pong > 0 && (now_ms - last_pong) > kPongTimeoutMs) {
            timeout_conns.push_back(conn);
          } else {
            ping_conns.push_back(conn);
          }
        } catch (const std::bad_any_cast&) {
        }
      }
    }
  }

  for (const auto& conn : ping_conns) {
    if (conn->connected()) conn->send(ping_frame);
  }
  for (const auto& conn : timeout_conns) {
    LogInfo("Heartbeat timeout, closing connection: " + conn->peerAddress().toIpPort());
    conn->shutdown();
  }
}

void CometServer::AddUserToRoom(int64_t room_id, int64_t user_id) {
  bool joined = false;
  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    auto res = room_users_[room_id].insert(user_id);
    if (!res.second) return;
    user_rooms_[user_id].insert(room_id);
    joined = true;
  }
  if (joined) {
    NotifyRoomJoin(room_id, user_id);
  }
}

void CometServer::RemoveUserFromRoom(int64_t room_id, int64_t user_id) {
  bool left = false;
  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    auto it = room_users_.find(room_id);
    if (it == room_users_.end()) return;
    if (it->second.erase(user_id) == 0) return;
    if (it->second.empty()) {
      room_users_.erase(it);
    }
    auto ur_it = user_rooms_.find(user_id);
    if (ur_it != user_rooms_.end()) {
      ur_it->second.erase(room_id);
      if (ur_it->second.empty()) {
        user_rooms_.erase(ur_it);
      }
    }
    left = true;
  }
  if (left) {
    NotifyRoomLeave(room_id, user_id);
  }
}

void CometServer::OnTextMessage(const TcpConnectionPtr& conn,
                                const std::shared_ptr<ConnState>& state,
                                const std::string& payload) {
  UpstreamMessageMeta meta;
  if (!ParseUpstreamMessage(payload, &meta)) {
    conn->send(BuildWebSocketTextFrame(BuildErrorJson("invalid message format")));
    return;
  }

  int64_t uid = state->user_id.load();
  const std::string& type = meta.type;
  std::string scene;

  if (type == "single_chat") {
    if (meta.to_user_id <= 0) {
      conn->send(BuildWebSocketTextFrame(BuildErrorJson("to_user_id must be positive")));
      return;
    }
    scene = "single";
  } else if (type == "chatroom" || type == "chatroom_msg") {
    if (meta.group_id <= 0) {
      conn->send(BuildWebSocketTextFrame(BuildErrorJson("group_id(room_id) must be positive")));
      return;
    }
    scene = "chatroom";
  } else if (type == "danmaku") {
    if (meta.video_id.empty() || meta.group_id <= 0) {
      conn->send(BuildWebSocketTextFrame(BuildErrorJson("video_id and group_id required for danmaku")));
      return;
    }
    scene = "danmaku";
  } else if (type == "chatroom_join" || type == "chatroom_leave") {
    if (meta.group_id <= 0) {
      conn->send(BuildWebSocketTextFrame(BuildErrorJson("group_id(room_id) must be positive")));
      return;
    }
    if (type == "chatroom_join") {
      AddUserToRoom(meta.group_id, uid);
      conn->send(BuildWebSocketTextFrame(R"({"type":"ack","op":"chatroom_join"})"));
    } else {
      RemoveUserFromRoom(meta.group_id, uid);
      conn->send(BuildWebSocketTextFrame(R"({"type":"ack","op":"chatroom_leave"})"));
    }
    return;
  } else {
    conn->send(BuildWebSocketTextFrame(BuildErrorJson("unsupported type")));
    return;
  }

  if (!logic_stub_) {
    conn->send(BuildWebSocketTextFrame(BuildErrorJson("logic not available")));
    return;
  }

  UpstreamMessageRequest req;
  req.set_from_user_id(uid);
  req.set_scene(scene);
  req.set_client_msg_id(meta.client_msg_id);
  req.set_comet_id(comet_id_);
  req.set_conn_id(state->conn_id);
  req.set_received_time_ms(SystemNowMs());
  if (scene == "single") {
    req.set_to_user_id(meta.to_user_id);
  } else if (scene == "chatroom") {
    req.set_group_id(meta.group_id);
  } else if (scene == "danmaku") {
    req.set_group_id(meta.group_id);
    req.set_video_id(meta.video_id);
    req.set_timeline_ms(meta.timeline_ms);
  }
  req.set_content_json(payload);

  if (use_stream_ && stream_running_.load()) {
    StreamMessage stream_msg;
    *stream_msg.mutable_upstream() = std::move(req);
    SendToStream(std::move(stream_msg), [conn](const StreamResponse& resp) {
      if (!conn->connected()) return;
      if (resp.error().code() != 0) {
        conn->send(BuildWebSocketTextFrame(BuildErrorJson(resp.error().message())));
        return;
      }
      conn->send(BuildWebSocketTextFrame(BuildAckJson(resp.upstream_reply().message())));
    });
  } else {
    auto* stub = logic_stub_.get();
    grpc_pool_.Submit([conn, stub, req = std::move(req)]() {
      UpstreamMessageReply rep;
      grpc::ClientContext rpc_ctx;
      rpc_ctx.set_deadline(std::chrono::system_clock::now() +
                           std::chrono::seconds(kRpcTimeoutSeconds));
      auto status = stub->SendUpstreamMessage(&rpc_ctx, req, &rep);
      if (!conn->connected()) return;
      if (!status.ok() || rep.error().code() != 0) {
        std::string msg = status.ok() ? rep.error().message() : status.error_message();
        LogError("SendUpstreamMessage failed: " + msg);
        conn->send(BuildWebSocketTextFrame(BuildErrorJson(msg)));
        return;
      }
      conn->send(BuildWebSocketTextFrame(BuildAckJson(rep.message())));
    });
  }
}

void CometServer::OnMessage(const TcpConnectionPtr& conn,
                            Buffer* buf,
                            muduo::Timestamp ts) {
  (void)ts;
  std::shared_ptr<ConnState> state;
  try {
    state = std::any_cast<std::shared_ptr<ConnState>>(conn->getContext());
  } catch (const std::bad_any_cast&) {
    return;
  }
  if (!state) return;

  int cur = state->state.load();
  if (cur == ConnState::kHandshake) {
    HandleHandshake(conn, buf, state);
  } else if (cur == ConnState::kOpen) {
    HandleWebSocketFrame(conn, buf, state);
  }
}

void CometServer::NotifyUserOffline(int64_t user_id, const std::string& conn_id) {
  if (!logic_stub_) return;
  auto* stub = logic_stub_.get();
  std::string comet_id = comet_id_;
  grpc_pool_.Submit([stub, user_id, comet_id, conn_id]() {
    UserOfflineRequest req;
    req.set_user_id(user_id);
    req.set_comet_id(comet_id);
    req.set_conn_id(conn_id);
    SimpleReply rep;
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() +
                     std::chrono::seconds(kRpcTimeoutSeconds));
    auto status = stub->UserOffline(&ctx, req, &rep);
    if (!status.ok() || rep.error().code() != 0) {
      LogError("UserOffline failed for user " + std::to_string(user_id));
    }
  });
}

void CometServer::NotifyRoomJoin(int64_t room_id, int64_t user_id) {
  if (!logic_stub_) return;
  auto* stub = logic_stub_.get();
  std::string comet_id = comet_id_;
  grpc_pool_.Submit([stub, room_id, user_id, comet_id]() {
    RoomReportRequest req;
    req.set_room_id(room_id);
    req.set_user_id(user_id);
    req.set_comet_id(comet_id);
    SimpleReply rep;
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() +
                     std::chrono::seconds(kRpcTimeoutSeconds));
    auto status = stub->ReportRoomJoin(&ctx, req, &rep);
    if (!status.ok() || rep.error().code() != 0) {
      LogError("ReportRoomJoin failed for room " + std::to_string(room_id));
    }
  });
}

void CometServer::NotifyRoomLeave(int64_t room_id, int64_t user_id) {
  if (!logic_stub_) return;
  auto* stub = logic_stub_.get();
  std::string comet_id = comet_id_;
  grpc_pool_.Submit([stub, room_id, user_id, comet_id]() {
    RoomReportRequest req;
    req.set_room_id(room_id);
    req.set_user_id(user_id);
    req.set_comet_id(comet_id);
    SimpleReply rep;
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() +
                     std::chrono::seconds(kRpcTimeoutSeconds));
    auto status = stub->ReportRoomLeave(&ctx, req, &rep);
    if (!status.ok() || rep.error().code() != 0) {
      LogError("ReportRoomLeave failed for room " + std::to_string(room_id));
    }
  });
}

void CometServer::PushToRoom(const ChatMessage& msg, int64_t room_id) {
  std::vector<TcpConnectionPtr> conns;
  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    auto rit = room_users_.find(room_id);
    if (rit == room_users_.end()) return;
    for (int64_t uid : rit->second) {
      auto uit = user_conns_.find(uid);
      if (uit == user_conns_.end()) continue;
      for (const auto& c : uit->second) {
        conns.push_back(c);
      }
    }
  }
  if (conns.empty()) return;

  std::string payload = msg.content_json().empty()
                            ? nlohmann::json({{"msg_id", msg.msg_id()}}).dump()
                            : msg.content_json();
  std::string frame = BuildWebSocketTextFrame(payload);
  for (const auto& c : conns) {
    if (c->connected()) c->send(frame);
  }
}

void CometServer::PushToAll(const ChatMessage& msg) {
  std::vector<TcpConnectionPtr> conns;
  {
    std::lock_guard<std::mutex> lock(conns_mu_);
    for (const auto& kv : user_conns_) {
      for (const auto& c : kv.second) {
        conns.push_back(c);
      }
    }
  }
  if (conns.empty()) return;

  std::string payload = msg.content_json().empty()
                            ? nlohmann::json({{"msg_id", msg.msg_id()}}).dump()
                            : msg.content_json();
  std::string frame = BuildWebSocketTextFrame(payload);
  for (const auto& c : conns) {
    if (c->connected()) c->send(frame);
  }
}

}  // namespace impus
