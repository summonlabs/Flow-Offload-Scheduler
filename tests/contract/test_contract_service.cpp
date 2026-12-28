// Flow Offload Scheduler - contract of the service and its client.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.

#include <thread>

#include "contract.hpp"

using namespace contract;

FOS_TEST(a_service_without_workers_serves) {
  Engine engine;
  FOS_REQUIRE(engine.open().ok());
  ServiceConfig config{};
  config.workers = 0;
  Service service(engine, config);
  FOS_REQUIRE(service.start().ok());
  std::thread runner([&service] { service.run(); });
  Client client;
  FOS_CHECK(client.connect("127.0.0.1", service.port()).ok());
  HelloResponse hello{};
  FOS_CHECK(client.hello("contract", hello).ok());
  FOS_CHECK(client.shutdown_server().ok());
  runner.join();
  service.shutdown();
}

FOS_TEST(the_reason_a_frame_was_refused_reaches_the_caller) {
  Engine engine;
  FOS_REQUIRE(engine.open().ok());
  Service service(engine);
  FOS_REQUIRE(service.start().ok());
  std::thread runner([&service] { service.run(); });
  {
    Client client;
    FOS_CHECK(client.connect("127.0.0.1", service.port()).ok());
    std::vector<std::byte> response;
    ReasonCode status = ReasonCode::Ok;
    FOS_CHECK_EQ(client.call(static_cast<Operation>(12), {}, response, status).code(),
                 ReasonCode::ProtocolUnknownOperation);
  }
  service.request_stop();
  runner.join();
  service.shutdown();
}

FOS_TEST(a_client_never_reads_on_in_the_middle_of_an_answer) {
  Engine engine;
  FOS_REQUIRE(engine.open().ok());
  Service service(engine);
  FOS_REQUIRE(service.start().ok());
  std::thread runner([&service] { service.run(); });
  {
    Client client;
    // Large enough for the request, too small for the answer.
    FOS_CHECK(client.connect("127.0.0.1", service.port(), 80).ok());
    HelloResponse hello{};
    FOS_CHECK_EQ(client.hello("c", hello).code(), ReasonCode::ProtocolOversizedFrame);
    FOS_CHECK(!client.connected());
  }
  service.request_stop();
  runner.join();
  service.shutdown();
}
