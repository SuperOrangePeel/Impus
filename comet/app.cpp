#include "app.h"

#include "comet_grpc_service.h"
#include "comet_server.h"
#include "logging.h"
#include "signal_handler.h"

#include <grpcpp/grpcpp.h>

#include <thread>

namespace impus {

void RunComet(const Config& cfg) {
  EventLoop loop;
  CometServer server(&loop, cfg);
  server.SetThreadNum(cfg.comet_io_threads);
  server.Start();
  LogInfo("Comet WebSocket server listening on port " +
          std::to_string(cfg.listen_port));

  std::string addr = cfg.listen_addr + ":" + std::to_string(cfg.comet_grpc_port);
  grpc::ServerBuilder builder;
  CometServiceImpl grpcService(&server);
  builder.AddListeningPort(addr, grpc::InsecureServerCredentials());
  builder.RegisterService(&grpcService);
  std::unique_ptr<grpc::Server> grpcServer = builder.BuildAndStart();
  LogInfo("Comet gRPC server listening on " + addr);

  InstallSignalHandler([&loop, &grpcServer]() {
    loop.quit();
    if (grpcServer) {
      grpcServer->Shutdown();
    }
  });

  std::thread grpc_thread([&grpcServer]() {
    grpcServer->Wait();
  });

  loop.loop();

  LogInfo("Comet shutting down gracefully...");
  if (grpcServer) {
    grpcServer->Shutdown();
  }
  if (grpc_thread.joinable()) {
    grpc_thread.join();
  }
  server.Stop();
  LogInfo("Comet shutdown complete");
}

}  // namespace impus
