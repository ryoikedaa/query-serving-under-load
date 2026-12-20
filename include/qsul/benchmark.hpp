#pragma once

#include "qsul/catalog.hpp"
#include "qsul/server.hpp"
#include "qsul/types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qsul {

enum class LoadPhase {
  Steady,
  Burst,
  Recovery,
};

inline const char* to_string(LoadPhase phase) {
  switch (phase) {
    case LoadPhase::Steady:
      return "steady";
    case LoadPhase::Burst:
      return "burst";
    case LoadPhase::Recovery:
      return "recovery";
  }
  return "unknown";
}

enum class RequestDisposition {
  Rejected,
  Failed,
  Completed,
};

inline const char* to_string(RequestDisposition disposition) {
  switch (disposition) {
    case RequestDisposition::Rejected:
      return "rejected";
    case RequestDisposition::Failed:
      return "failed";
    case RequestDisposition::Completed:
      return "completed";
  }
  return "unknown";
}

struct Arrival {
  std::uint64_t request_id = 0;
  QueryClass query_class = QueryClass::ScanFilterProject;
  LoadPhase phase = LoadPhase::Steady;
  std::chrono::nanoseconds scheduled_offset{0};
};

struct BenchmarkConfig {
  std::string name = "measure";
  std::uint64_t seed = 20261221;
  std::size_t worker_count = 2;
  std::size_t short_queue_capacity = 4;
  std::size_t deep_queue_capacity = 64;
  int measured_trials = 5;
  double steady_rps = 180.0;
  double burst_rps = 900.0;
  double recovery_rps = 180.0;
  std::chrono::milliseconds steady_duration{800};
  std::chrono::milliseconds burst_duration{400};
  std::chrono::milliseconds recovery_duration{800};
  double join_share = 0.20;
  /// End-to-end budgets from scheduled arrival. Set from the pilot, before
  /// any policy comparison.
  std::chrono::nanoseconds short_latency_budget{std::chrono::milliseconds(25)};
  std::chrono::nanoseconds long_latency_budget{std::chrono::milliseconds(80)};
};

struct RequestSample {
  std::string policy;
  int trial_index = 0;
  std::uint64_t request_id = 0;
  QueryClass query_class = QueryClass::ScanFilterProject;
  LoadPhase phase = LoadPhase::Steady;
  RequestDisposition disposition = RequestDisposition::Rejected;
  std::chrono::steady_clock::time_point scheduled{};
  std::chrono::steady_clock::time_point submitted{};
  std::chrono::steady_clock::time_point started{};
  std::chrono::steady_clock::time_point completed{};
  std::chrono::nanoseconds generator_lateness{0};
  std::chrono::nanoseconds driver_delay{0};
  std::chrono::nanoseconds queue_wait{0};
  std::chrono::nanoseconds service_time{0};
  std::chrono::nanoseconds e2e_from_scheduled{0};
  std::chrono::nanoseconds e2e_from_submission{0};
  std::size_t observed_rows = 0;
  std::uint64_t observed_checksum = 0;
  bool on_time = false;
};

struct LatencyStats {
  std::size_t count = 0;
  double p50_ms = 0.0;
  double p95_ms = 0.0;
  double p99_ms = 0.0;
};

struct TrialSummary {
  std::string policy;
  int trial_index = 0;
  std::size_t queue_capacity = 0;
  std::size_t offered = 0;
  std::size_t accepted = 0;
  std::size_t rejected = 0;
  std::size_t failed = 0;
  std::size_t completed = 0;
  std::size_t on_time_completed = 0;
  double offered_seconds = 0.0;
  double observation_seconds = 0.0;
  double on_time_completions_per_second = 0.0;
  double on_time_fraction_of_offered = 0.0;
  double rejection_rate = 0.0;
  LatencyStats short_e2e;
  LatencyStats long_e2e;
  LatencyStats driver_delay;
  LatencyStats queue_wait;
  LatencyStats generator_lateness;
  double recovery_ms = -1.0;
  bool recovery_interpretable = false;
  std::uint64_t checksum_sink = 0;
};

struct PolicyAggregate {
  std::string policy;
  std::size_t queue_capacity = 0;
  std::vector<TrialSummary> trials;
};

struct BenchmarkReport {
  BenchmarkConfig config;
  CatalogConfig catalog_config;
  std::string compiler;
  std::string build_type;
  std::string hardware;
  std::vector<std::string> policy_order;
  PolicyAggregate short_queue;
  PolicyAggregate deep_queue;
  std::vector<RequestSample> raw_samples;
};

[[nodiscard]] BenchmarkConfig smoke_benchmark_config();
[[nodiscard]] BenchmarkConfig measure_benchmark_config();
[[nodiscard]] std::vector<Arrival> make_arrival_schedule(const BenchmarkConfig& config);

/// Run one policy trial with a fresh executor. Fixture generation is outside
/// the timed offer window and must already be done by the caller.
[[nodiscard]] TrialSummary run_policy_trial(const QueryServer& server, const BenchmarkConfig& config,
                                            const std::vector<Arrival>& schedule,
                                            const std::string& policy, std::size_t queue_capacity,
                                            int trial_index, std::vector<RequestSample>* raw_out);

[[nodiscard]] BenchmarkReport run_benchmark(const BenchmarkConfig& config, bool keep_raw_samples);

void write_benchmark_report(const BenchmarkReport& report, const std::string& summary_path,
                            const std::string& raw_path);

[[nodiscard]] bool counters_reconcile(const TrialSummary& summary);

}  // namespace qsul
