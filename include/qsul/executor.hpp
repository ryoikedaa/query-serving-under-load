#pragma once

#include "qsul/server.hpp"
#include "qsul/types.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace qsul {

/// Nonblocking admission result. Rejected submissions never create a terminal
/// outcome; the caller still owns the request.
enum class SubmitStatus {
  Accepted,
  QueueFull,
  Shutdown,
};

inline const char* to_string(SubmitStatus status) {
  switch (status) {
    case SubmitStatus::Accepted:
      return "accepted";
    case SubmitStatus::QueueFull:
      return "queue_full";
    case SubmitStatus::Shutdown:
      return "shutdown";
  }
  return "unknown";
}

enum class TerminalStatus {
  Succeeded,
  Failed,
};

/// One observable end state for an accepted request. `completion_count` is
/// incremented exactly once when that state is published.
struct TerminalOutcome {
  std::uint64_t request_id = 0;
  TerminalStatus status = TerminalStatus::Failed;
  QueryResponse response;
  std::string error;
  std::shared_ptr<std::atomic<int>> completion_count;
};

struct SubmitResult {
  SubmitStatus status = SubmitStatus::Shutdown;
  std::future<TerminalOutcome> outcome;
};

/// Optional worker hooks used by deterministic tests. Both callbacks run on the
/// worker thread after dequeue and outside the queue lock.
struct SubmitHooks {
  std::function<void(std::uint64_t request_id)> on_dequeue;
  std::function<void()> before_execute;
};

struct ExecutorConfig {
  std::size_t worker_count = 2;
  /// Maximum pending requests. Work already running does not count.
  std::size_t queue_capacity = 8;
};

/// Bounded C++20 executor: fixed workers, mutex-protected FIFO queue, and a
/// condition variable with a predicate.
///
/// Ownership:
/// - Construction starts `worker_count` threads. The executor owns those
///   threads until `shutdown()` joins them.
/// - On `QueueFull` or `Shutdown`, the caller still owns the submitted inputs.
/// - On `Accepted`, the executor owns the moved task until a worker dequeues it.
/// - After dequeue, the worker owns the task, its mutable query state, and the
///   result table. Shared catalog/server inputs stay with the caller and must
///   remain alive and immutable until `shutdown()` returns.
/// - The worker publishes one `TerminalOutcome` into the request's shared
///   state. The caller owns that outcome after `future.get()`.
///
/// Shutdown:
/// - First call rejects new submissions, wakes workers, drains every accepted
///   task, then joins the threads.
/// - Later calls are no-ops.
/// - A task exception becomes `TerminalStatus::Failed`. The worker stays alive
///   and can run later requests.
class BoundedExecutor {
 public:
  using TaskFn = std::function<QueryResponse()>;

  explicit BoundedExecutor(ExecutorConfig config);
  ~BoundedExecutor();

  BoundedExecutor(const BoundedExecutor&) = delete;
  BoundedExecutor& operator=(const BoundedExecutor&) = delete;

  [[nodiscard]] std::size_t worker_count() const { return worker_count_; }
  [[nodiscard]] std::size_t queue_capacity() const { return queue_capacity_; }

  /// Nonblocking. Full-queue, admission, and closing all happen under `mutex_`.
  [[nodiscard]] SubmitResult try_submit(std::uint64_t request_id, TaskFn task,
                                        SubmitHooks hooks = {});

  /// Convenience wrapper that runs `server.execute(request)` on a worker.
  /// `server` must outlive every accepted query and `shutdown()`.
  [[nodiscard]] SubmitResult try_submit_query(const QueryServer& server, QueryRequest request,
                                              SubmitHooks hooks = {});

  void shutdown();

  [[nodiscard]] bool closed() const;

 private:
  struct PendingTask {
    std::uint64_t request_id = 0;
    TaskFn task;
    SubmitHooks hooks;
    std::shared_ptr<std::promise<TerminalOutcome>> promise;
    std::shared_ptr<std::atomic<int>> completion_count;
  };

  void worker_loop();
  void run_task(PendingTask task);
  static void publish(PendingTask& task, TerminalOutcome outcome);

  std::size_t worker_count_;
  std::size_t queue_capacity_;

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<PendingTask> queue_;
  bool closed_ = false;

  std::vector<std::thread> workers_;
  std::once_flag shutdown_once_;
};

}  // namespace qsul
