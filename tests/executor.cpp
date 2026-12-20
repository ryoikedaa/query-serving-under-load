#include "qsul/catalog.hpp"
#include "qsul/executor.hpp"
#include "qsul/known_answer.hpp"
#include "qsul/server.hpp"
#include "qsul/types.hpp"

#include "rqe/compare.hpp"
#include "rqe/operators.hpp"
#include "rqe/schema.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kTimeout = std::chrono::seconds(5);

int failures = 0;

void expect(bool cond, const std::string& msg) {
  if (!cond) {
    std::cerr << "FAIL: " << msg << '\n';
    ++failures;
  } else {
    std::cout << "PASS: " << msg << '\n';
  }
}

qsul::Catalog make_fixture_catalog() {
  qsul::Catalog catalog;
  catalog.scan_table =
      std::make_shared<const rqe::Table>(qsul::scan_known_answer_input());
  catalog.scan_payload_lt = 30;
  const rqe::QueryPlan plan = qsul::join_known_answer_plan(rqe::JoinAlgorithm::Hash);
  catalog.join_left = std::make_shared<const rqe::Table>(plan.left);
  catalog.join_right = std::make_shared<const rqe::Table>(plan.right);
  catalog.join_left_payload_ge = 100;
  catalog.join_algorithm = rqe::JoinAlgorithm::Hash;
  return catalog;
}

rqe::Table expected_scan_fixture() {
  rqe::Table scanned = rqe::scan(qsul::scan_known_answer_input());
  rqe::Table filtered = rqe::filter(scanned, "payload", rqe::CompareOp::Lt, 30);
  return rqe::project(filtered, {"id", "payload"});
}

qsul::QueryRequest make_request(qsul::QueryClass query_class, std::uint64_t id) {
  qsul::QueryRequest request;
  request.query_class = query_class;
  request.request_id = id;
  return request;
}

bool wait_ready(std::future<qsul::TerminalOutcome>& future) {
  return future.wait_for(kTimeout) == std::future_status::ready;
}

bool wait_flag(const std::atomic<bool>& flag) {
  const auto deadline = Clock::now() + kTimeout;
  while (!flag.load()) {
    if (Clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

qsul::TerminalOutcome take_outcome(qsul::SubmitResult& submitted, const std::string& label) {
  expect(submitted.status == qsul::SubmitStatus::Accepted, label + " accepted");
  expect(submitted.outcome.valid(), label + " has a future");
  if (!submitted.outcome.valid() || !wait_ready(submitted.outcome)) {
    expect(false, label + " reached a terminal outcome before timeout");
    return {};
  }
  qsul::TerminalOutcome outcome = submitted.outcome.get();
  expect(outcome.completion_count != nullptr, label + " has a completion counter");
  if (outcome.completion_count) {
    expect(outcome.completion_count->load() == 1, label + " has exactly one terminal outcome");
  }
  return outcome;
}

void expect_scan_match(const qsul::TerminalOutcome& outcome, std::uint64_t id) {
  expect(outcome.request_id == id, "scan outcome id " + std::to_string(id));
  expect(outcome.status == qsul::TerminalStatus::Succeeded, "scan request succeeded");
  const auto diff = rqe::compare_tables(expected_scan_fixture(), outcome.response.result);
  expect(diff.equal, "scan result matches known fixture (" + diff.message + ")");
  expect(outcome.response.result.num_rows() == 5, "scan fixture row count is 5");
}

void expect_join_match(const qsul::TerminalOutcome& outcome, std::uint64_t id) {
  expect(outcome.request_id == id, "join outcome id " + std::to_string(id));
  expect(outcome.status == qsul::TerminalStatus::Succeeded, "join request succeeded");
  const auto diff =
      rqe::compare_tables(qsul::join_known_answer_expected(), outcome.response.result);
  expect(diff.equal, "join result matches known fixture (" + diff.message + ")");
  expect(outcome.response.result.num_rows() == 6, "join fixture row count is 6");
}

void test_fifo_single_worker(const qsul::QueryServer& server) {
  qsul::BoundedExecutor executor({.worker_count = 1, .queue_capacity = 8});

  std::atomic<bool> first_started{false};
  std::promise<void> release_first;
  std::shared_future<void> release_future = release_first.get_future().share();
  std::mutex order_mutex;
  std::vector<std::uint64_t> dequeue_order;

  auto hooks_for = [&](bool block_first) {
    qsul::SubmitHooks hooks;
    hooks.on_dequeue = [&](std::uint64_t id) {
      std::lock_guard<std::mutex> lock(order_mutex);
      dequeue_order.push_back(id);
    };
    if (block_first) {
      hooks.before_execute = [&] {
        first_started.store(true);
        if (release_future.wait_for(kTimeout) != std::future_status::ready) {
          throw std::runtime_error("FIFO release timed out");
        }
      };
    }
    return hooks;
  };

  auto first = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 1), hooks_for(true));
  expect(first.status == qsul::SubmitStatus::Accepted, "FIFO first request accepted");
  expect(wait_flag(first_started), "FIFO first request started on the single worker");

  auto second = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 2), hooks_for(false));
  auto third = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 3), hooks_for(false));
  auto fourth = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 4), hooks_for(false));
  expect(second.status == qsul::SubmitStatus::Accepted, "FIFO second request accepted");
  expect(third.status == qsul::SubmitStatus::Accepted, "FIFO third request accepted");
  expect(fourth.status == qsul::SubmitStatus::Accepted, "FIFO fourth request accepted");

  release_first.set_value();

  expect_scan_match(take_outcome(first, "FIFO request 1"), 1);
  expect_join_match(take_outcome(second, "FIFO request 2"), 2);
  expect_scan_match(take_outcome(third, "FIFO request 3"), 3);
  expect_join_match(take_outcome(fourth, "FIFO request 4"), 4);

  executor.shutdown();
  std::lock_guard<std::mutex> lock(order_mutex);
  expect(dequeue_order == std::vector<std::uint64_t>({1, 2, 3, 4}),
         "single-worker dequeue order is FIFO");
}

void test_full_queue(const qsul::QueryServer& server) {
  qsul::BoundedExecutor executor({.worker_count = 1, .queue_capacity = 2});

  std::atomic<bool> blocker_started{false};
  std::promise<void> release_blocker;
  std::shared_future<void> release_future = release_blocker.get_future().share();

  qsul::SubmitHooks blocker_hooks;
  blocker_hooks.before_execute = [&] {
    blocker_started.store(true);
    if (release_future.wait_for(kTimeout) != std::future_status::ready) {
      throw std::runtime_error("full-queue release timed out");
    }
  };

  auto running = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 10), blocker_hooks);
  expect(running.status == qsul::SubmitStatus::Accepted, "full-queue blocker accepted");
  expect(wait_flag(blocker_started), "full-queue blocker is running");

  auto pending_a = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 11));
  auto pending_b = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 12));
  expect(pending_a.status == qsul::SubmitStatus::Accepted, "first pending slot accepted");
  expect(pending_b.status == qsul::SubmitStatus::Accepted, "second pending slot accepted");

  auto rejected = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 13));
  expect(rejected.status == qsul::SubmitStatus::QueueFull, "third pending request sees full queue");
  expect(!rejected.outcome.valid(), "full-queue rejection creates no terminal outcome");

  release_blocker.set_value();
  expect_scan_match(take_outcome(running, "full-queue running"), 10);
  expect_join_match(take_outcome(pending_a, "full-queue pending A"), 11);
  expect_scan_match(take_outcome(pending_b, "full-queue pending B"), 12);
  executor.shutdown();
}

void test_concurrent_producers(const qsul::QueryServer& server) {
  qsul::BoundedExecutor executor({.worker_count = 3, .queue_capacity = 32});
  constexpr int kProducers = 4;
  constexpr int kPerProducer = 8;

  std::promise<void> start;
  std::shared_future<void> start_future = start.get_future().share();
  std::mutex results_mutex;
  std::vector<qsul::SubmitResult> accepted;
  accepted.reserve(static_cast<std::size_t>(kProducers * kPerProducer));
  std::atomic<int> full_retries{0};

  std::vector<std::thread> producers;
  producers.reserve(kProducers);
  for (int p = 0; p < kProducers; ++p) {
    producers.emplace_back([&, p] {
      if (start_future.wait_for(kTimeout) != std::future_status::ready) {
        return;
      }
      for (int i = 0; i < kPerProducer; ++i) {
        const std::uint64_t id = static_cast<std::uint64_t>(1000 + p * kPerProducer + i);
        const auto query_class =
            (i % 2 == 0) ? qsul::QueryClass::ScanFilterProject : qsul::QueryClass::Join;
        qsul::SubmitResult submitted;
        const auto deadline = Clock::now() + kTimeout;
        do {
          submitted = executor.try_submit_query(server, make_request(query_class, id));
          if (submitted.status == qsul::SubmitStatus::QueueFull) {
            full_retries.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
        } while (submitted.status == qsul::SubmitStatus::QueueFull && Clock::now() < deadline);

        std::lock_guard<std::mutex> lock(results_mutex);
        accepted.push_back(std::move(submitted));
      }
    });
  }

  start.set_value();
  for (auto& producer : producers) {
    producer.join();
  }

  expect(accepted.size() == static_cast<std::size_t>(kProducers * kPerProducer),
         "concurrent producers collected every submission");
  for (auto& submitted : accepted) {
    qsul::TerminalOutcome outcome = take_outcome(submitted, "concurrent request");
    if (outcome.response.query_class == qsul::QueryClass::Join) {
      expect_join_match(outcome, outcome.request_id);
    } else {
      expect_scan_match(outcome, outcome.request_id);
    }
  }
  executor.shutdown();
}

void test_task_failure(const qsul::QueryServer& server) {
  qsul::BoundedExecutor executor({.worker_count = 1, .queue_capacity = 4});

  auto failed = executor.try_submit(20, []() -> qsul::QueryResponse {
    throw std::runtime_error("injected query failure");
  });
  auto later = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 21));

  qsul::TerminalOutcome failed_outcome = take_outcome(failed, "failing request");
  expect(failed_outcome.status == qsul::TerminalStatus::Failed, "failing request is Failed");
  expect(failed_outcome.error.find("injected query failure") != std::string::npos,
         "failing request records the exception text");

  expect_join_match(take_outcome(later, "request after failure"), 21);
  executor.shutdown();
}

void test_idle_shutdown() {
  qsul::BoundedExecutor executor({.worker_count = 2, .queue_capacity = 4});
  executor.shutdown();
  executor.shutdown();
  expect(executor.closed(), "idle shutdown marks the executor closed");

  auto rejected = executor.try_submit(30, [] { return qsul::QueryResponse{}; });
  expect(rejected.status == qsul::SubmitStatus::Shutdown, "idle shutdown rejects new work");
  expect(!rejected.outcome.valid(), "shutdown rejection creates no terminal outcome");
}

void test_shutdown_while_queued(const qsul::QueryServer& server) {
  qsul::BoundedExecutor executor({.worker_count = 1, .queue_capacity = 4});

  std::atomic<bool> blocker_started{false};
  std::promise<void> release_blocker;
  std::shared_future<void> release_future = release_blocker.get_future().share();

  qsul::SubmitHooks blocker_hooks;
  blocker_hooks.before_execute = [&] {
    blocker_started.store(true);
    if (release_future.wait_for(kTimeout) != std::future_status::ready) {
      throw std::runtime_error("shutdown-drain release timed out");
    }
  };

  auto running = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 40), blocker_hooks);
  expect(running.status == qsul::SubmitStatus::Accepted, "drain blocker accepted");
  expect(wait_flag(blocker_started), "drain blocker is running");

  auto queued_a = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 41));
  auto queued_b = executor.try_submit_query(
      server, make_request(qsul::QueryClass::ScanFilterProject, 42));
  expect(queued_a.status == qsul::SubmitStatus::Accepted, "queued drain request A accepted");
  expect(queued_b.status == qsul::SubmitStatus::Accepted, "queued drain request B accepted");

  std::promise<void> shutdown_done;
  std::future<void> shutdown_future = shutdown_done.get_future();
  std::thread shutdown_thread([&] {
    executor.shutdown();
    shutdown_done.set_value();
  });

  const auto close_deadline = Clock::now() + kTimeout;
  while (!executor.closed() && Clock::now() < close_deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  expect(executor.closed(), "shutdown transitions to closing while work is queued");

  auto rejected = executor.try_submit_query(
      server, make_request(qsul::QueryClass::Join, 43));
  expect(rejected.status == qsul::SubmitStatus::Shutdown,
         "shutdown while queued rejects new submissions");
  expect(!rejected.outcome.valid(), "queued-shutdown rejection creates no terminal outcome");

  release_blocker.set_value();
  expect(shutdown_future.wait_for(kTimeout) == std::future_status::ready,
         "shutdown drains queued work and joins before timeout");
  shutdown_thread.join();

  expect_scan_match(take_outcome(running, "drain running"), 40);
  expect_join_match(take_outcome(queued_a, "drain queued A"), 41);
  expect_scan_match(take_outcome(queued_b, "drain queued B"), 42);

  executor.shutdown();
}

}  // namespace

int main() {
  const qsul::QueryServer server(make_fixture_catalog());

  test_fifo_single_worker(server);
  test_full_queue(server);
  test_concurrent_producers(server);
  test_task_failure(server);
  test_idle_shutdown();
  test_shutdown_while_queued(server);

  if (failures != 0) {
    std::cerr << failures << " executor check(s) failed\n";
    return 1;
  }
  std::cout << "all executor checks passed\n";
  return 0;
}
