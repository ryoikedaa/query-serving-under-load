#include "qsul/executor.hpp"

#include <exception>
#include <stdexcept>
#include <utility>

namespace qsul {

BoundedExecutor::BoundedExecutor(ExecutorConfig config)
    : worker_count_(config.worker_count), queue_capacity_(config.queue_capacity) {
  if (worker_count_ == 0) {
    throw std::invalid_argument("executor worker_count must be > 0");
  }
  if (queue_capacity_ == 0) {
    throw std::invalid_argument("executor queue_capacity must be > 0");
  }
  workers_.reserve(worker_count_);
  for (std::size_t i = 0; i < worker_count_; ++i) {
    workers_.emplace_back([this] { worker_loop(); });
  }
}

BoundedExecutor::~BoundedExecutor() { shutdown(); }

SubmitResult BoundedExecutor::try_submit(std::uint64_t request_id, TaskFn task, SubmitHooks hooks) {
  if (!task) {
    throw std::invalid_argument("executor task must be callable");
  }

  auto promise = std::make_shared<std::promise<TerminalOutcome>>();
  auto completion_count = std::make_shared<std::atomic<int>>(0);
  SubmitResult result;
  result.outcome = promise->get_future();

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) {
      result.status = SubmitStatus::Shutdown;
      result.outcome = {};
      return result;
    }
    if (queue_.size() >= queue_capacity_) {
      result.status = SubmitStatus::QueueFull;
      result.outcome = {};
      return result;
    }
    PendingTask pending;
    pending.request_id = request_id;
    pending.task = std::move(task);
    pending.hooks = std::move(hooks);
    pending.promise = std::move(promise);
    pending.completion_count = std::move(completion_count);
    queue_.push_back(std::move(pending));
  }

  cv_.notify_one();
  result.status = SubmitStatus::Accepted;
  return result;
}

SubmitResult BoundedExecutor::try_submit_query(const QueryServer& server, QueryRequest request,
                                               SubmitHooks hooks) {
  const std::uint64_t request_id = request.request_id;
  return try_submit(
      request_id,
      [&server, request]() { return server.execute(request); },
      std::move(hooks));
}

void BoundedExecutor::shutdown() {
  std::call_once(shutdown_once_, [this] {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      closed_ = true;
    }
    cv_.notify_all();
    for (std::thread& worker : workers_) {
      if (worker.joinable()) {
        worker.join();
      }
    }
  });
}

bool BoundedExecutor::closed() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return closed_;
}

void BoundedExecutor::worker_loop() {
  for (;;) {
    PendingTask task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return closed_ || !queue_.empty(); });
      if (queue_.empty()) {
        return;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
    }
    run_task(std::move(task));
  }
}

void BoundedExecutor::publish(PendingTask& task, TerminalOutcome outcome) {
  outcome.request_id = task.request_id;
  outcome.completion_count = task.completion_count;
  const int previous = task.completion_count->fetch_add(1);
  if (previous != 0) {
    return;
  }
  task.promise->set_value(std::move(outcome));
}

void BoundedExecutor::run_task(PendingTask task) {
  TerminalOutcome outcome;
  try {
    if (task.hooks.on_dequeue) {
      task.hooks.on_dequeue(task.request_id);
    }
    if (task.hooks.before_execute) {
      task.hooks.before_execute();
    }
    outcome.response = task.task();
    outcome.status = TerminalStatus::Succeeded;
  } catch (const std::exception& ex) {
    outcome.status = TerminalStatus::Failed;
    outcome.error = ex.what();
  } catch (...) {
    outcome.status = TerminalStatus::Failed;
    outcome.error = "unknown task exception";
  }
  publish(task, std::move(outcome));
}

}  // namespace qsul
