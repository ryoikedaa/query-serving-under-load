#include "qsul/benchmark.hpp"

#include "qsul/executor.hpp"
#include "qsul/server.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#ifndef QSUL_COMPILER
#define QSUL_COMPILER "unknown"
#endif
#ifndef QSUL_BUILD_TYPE
#define QSUL_BUILD_TYPE "unknown"
#endif

#include <sys/utsname.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

namespace qsul {
namespace {

using Clock = std::chrono::steady_clock;

double to_ms(std::chrono::nanoseconds ns) {
  return std::chrono::duration<double, std::milli>(ns).count();
}

double to_s(std::chrono::nanoseconds ns) {
  return std::chrono::duration<double>(ns).count();
}

std::uint64_t observe_result(const rqe::Table& table) {
  std::uint64_t hash = 14695981039346656037ull;
  hash ^= static_cast<std::uint64_t>(table.num_rows());
  hash *= 1099511628211ull;
  for (const auto& row : table.rows()) {
    for (rqe::Value value : row) {
      hash ^= static_cast<std::uint64_t>(value);
      hash *= 1099511628211ull;
    }
  }
  return hash;
}

LatencyStats percentiles_ms(std::vector<double> values) {
  LatencyStats stats;
  stats.count = values.size();
  if (values.empty()) {
    return stats;
  }
  std::sort(values.begin(), values.end());
  auto at = [&](double q) {
    const double idx = q * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(idx);
    const std::size_t hi = std::min(lo + 1, values.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return values[lo] * (1.0 - frac) + values[hi] * frac;
  };
  stats.p50_ms = at(0.50);
  stats.p95_ms = at(0.95);
  stats.p99_ms = at(0.99);
  return stats;
}

void append_phase(std::vector<Arrival>& schedule, std::mt19937_64& rng, LoadPhase phase,
                  double rps, std::chrono::milliseconds duration,
                  std::chrono::nanoseconds phase_start, double join_share,
                  std::uint64_t& next_id) {
  if (rps <= 0.0 || duration.count() <= 0) {
    return;
  }
  const auto interval = std::chrono::duration<double>(1.0 / rps);
  const auto phase_end = phase_start + duration;
  std::bernoulli_distribution join_dist(join_share);
  auto offset = phase_start;
  while (offset < phase_end) {
    Arrival arrival;
    arrival.request_id = next_id++;
    arrival.query_class =
        join_dist(rng) ? QueryClass::Join : QueryClass::ScanFilterProject;
    arrival.phase = phase;
    arrival.scheduled_offset = std::chrono::duration_cast<std::chrono::nanoseconds>(offset);
    schedule.push_back(arrival);
    offset += std::chrono::duration_cast<std::chrono::nanoseconds>(interval);
  }
}

std::string detect_hardware() {
  std::ostringstream oss;
#if defined(__APPLE__)
  utsname info{};
  if (uname(&info) == 0) {
    oss << info.sysname << " " << info.release << " " << info.machine;
  }
  char brand[256] = {};
  std::size_t len = sizeof(brand);
  if (sysctlbyname("machdep.cpu.brand_string", brand, &len, nullptr, 0) == 0) {
    oss << "; " << brand;
  }
  int ncpu = 0;
  len = sizeof(ncpu);
  if (sysctlbyname("hw.ncpu", &ncpu, &len, nullptr, 0) == 0) {
    oss << "; ncpu=" << ncpu;
  }
#else
  oss << "hardware_concurrency=" << std::thread::hardware_concurrency();
#endif
  return oss.str();
}

void fill_trial_stats(TrialSummary& summary, const std::vector<RequestSample>& samples,
                      const BenchmarkConfig& config, Clock::time_point origin,
                      Clock::time_point last_completion) {
  std::vector<double> short_e2e;
  std::vector<double> long_e2e;
  std::vector<double> driver;
  std::vector<double> wait;
  std::vector<double> late;
  summary.checksum_sink = 0;

  for (const auto& sample : samples) {
    driver.push_back(to_ms(sample.driver_delay));
    late.push_back(to_ms(sample.generator_lateness));
    if (sample.disposition == RequestDisposition::Rejected) {
      ++summary.rejected;
      continue;
    }
    ++summary.accepted;
    wait.push_back(to_ms(sample.queue_wait));
    if (sample.disposition == RequestDisposition::Failed) {
      ++summary.failed;
      continue;
    }
    ++summary.completed;
    summary.checksum_sink ^= sample.observed_checksum + sample.request_id;
    if (sample.on_time) {
      ++summary.on_time_completed;
    }
    if (sample.query_class == QueryClass::Join) {
      long_e2e.push_back(to_ms(sample.e2e_from_scheduled));
    } else {
      short_e2e.push_back(to_ms(sample.e2e_from_scheduled));
    }
  }

  summary.offered = samples.size();
  summary.short_e2e = percentiles_ms(std::move(short_e2e));
  summary.long_e2e = percentiles_ms(std::move(long_e2e));
  summary.driver_delay = percentiles_ms(std::move(driver));
  summary.queue_wait = percentiles_ms(std::move(wait));
  summary.generator_lateness = percentiles_ms(std::move(late));
  summary.rejection_rate =
      summary.offered == 0 ? 0.0
                           : static_cast<double>(summary.rejected) / static_cast<double>(summary.offered);
  summary.on_time_fraction_of_offered =
      summary.offered == 0
          ? 0.0
          : static_cast<double>(summary.on_time_completed) / static_cast<double>(summary.offered);

  const auto offer_span = config.steady_duration + config.burst_duration + config.recovery_duration;
  summary.offered_seconds = std::chrono::duration<double>(offer_span).count();
  summary.observation_seconds = to_s(last_completion - origin);
  if (summary.observation_seconds <= 0.0) {
    summary.observation_seconds = summary.offered_seconds;
  }
  summary.on_time_completions_per_second =
      static_cast<double>(summary.on_time_completed) / summary.observation_seconds;

  // Recovery: first completed short query in the recovery phase after which the
  // next 10 completed short queries all meet the short budget.
  std::vector<const RequestSample*> recovery_short;
  for (const auto& sample : samples) {
    if (sample.phase == LoadPhase::Recovery &&
        sample.query_class == QueryClass::ScanFilterProject &&
        sample.disposition == RequestDisposition::Completed) {
      recovery_short.push_back(&sample);
    }
  }
  constexpr std::size_t kWindow = 10;
  if (recovery_short.size() >= kWindow) {
    for (std::size_t i = 0; i + kWindow <= recovery_short.size(); ++i) {
      bool ok = true;
      for (std::size_t j = 0; j < kWindow; ++j) {
        if (!recovery_short[i + j]->on_time) {
          ok = false;
          break;
        }
      }
      if (ok) {
        const auto burst_end =
            origin + config.steady_duration + config.burst_duration;
        summary.recovery_ms = to_ms(recovery_short[i]->completed - burst_end);
        if (summary.recovery_ms < 0.0) {
          summary.recovery_ms = 0.0;
        }
        summary.recovery_interpretable = true;
        break;
      }
    }
  }
}

void write_latency_line(std::ostream& out, const char* label, const LatencyStats& stats) {
  out << "  " << label << " n=" << stats.count << " p50_ms=" << stats.p50_ms
      << " p95_ms=" << stats.p95_ms << " p99_ms=" << stats.p99_ms << '\n';
}

void write_trial(std::ostream& out, const TrialSummary& trial) {
  out << "trial policy=" << trial.policy << " index=" << trial.trial_index
      << " queue_capacity=" << trial.queue_capacity << '\n';
  out << "  offered=" << trial.offered << " accepted=" << trial.accepted
      << " rejected=" << trial.rejected << " failed=" << trial.failed
      << " completed=" << trial.completed << '\n';
  out << "  rejection_rate=" << trial.rejection_rate
      << " on_time_completed=" << trial.on_time_completed
      << " on_time_completions_per_second=" << trial.on_time_completions_per_second
      << " on_time_fraction_of_offered=" << trial.on_time_fraction_of_offered << '\n';
  write_latency_line(out, "short_e2e_from_scheduled", trial.short_e2e);
  write_latency_line(out, "long_e2e_from_scheduled", trial.long_e2e);
  write_latency_line(out, "driver_delay", trial.driver_delay);
  write_latency_line(out, "queue_wait", trial.queue_wait);
  write_latency_line(out, "generator_lateness", trial.generator_lateness);
  if (trial.recovery_interpretable) {
    out << "  recovery_ms=" << trial.recovery_ms << '\n';
  } else {
    out << "  recovery_ms=uninterpretable\n";
  }
  out << "  checksum_sink=" << trial.checksum_sink << '\n';
}

LatencyStats median_of_trials(const std::vector<TrialSummary>& trials,
                              LatencyStats TrialSummary::*field) {
  std::vector<double> p50;
  std::vector<double> p95;
  std::vector<double> p99;
  std::size_t count = 0;
  for (const auto& trial : trials) {
    const LatencyStats& stats = trial.*field;
    if (stats.count == 0) {
      continue;
    }
    p50.push_back(stats.p50_ms);
    p95.push_back(stats.p95_ms);
    p99.push_back(stats.p99_ms);
    count += stats.count;
  }
  LatencyStats out;
  out.count = count;
  auto mid = [](std::vector<double> values) {
    if (values.empty()) {
      return 0.0;
    }
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
  };
  out.p50_ms = mid(std::move(p50));
  out.p95_ms = mid(std::move(p95));
  out.p99_ms = mid(std::move(p99));
  return out;
}

double median_metric(const std::vector<TrialSummary>& trials, double TrialSummary::*field) {
  std::vector<double> values;
  values.reserve(trials.size());
  for (const auto& trial : trials) {
    values.push_back(trial.*field);
  }
  if (values.empty()) {
    return 0.0;
  }
  std::sort(values.begin(), values.end());
  return values[values.size() / 2];
}

}  // namespace

BenchmarkConfig smoke_benchmark_config() {
  BenchmarkConfig config;
  config.name = "smoke";
  config.seed = 20261221;
  config.worker_count = 2;
  config.short_queue_capacity = 2;
  config.deep_queue_capacity = 16;
  config.measured_trials = 1;
  config.steady_rps = 80.0;
  config.burst_rps = 200.0;
  config.recovery_rps = 80.0;
  config.steady_duration = std::chrono::milliseconds(80);
  config.burst_duration = std::chrono::milliseconds(40);
  config.recovery_duration = std::chrono::milliseconds(80);
  config.join_share = 0.20;
  config.short_latency_budget = std::chrono::milliseconds(25);
  config.long_latency_budget = std::chrono::milliseconds(80);
  return config;
}

BenchmarkConfig measure_benchmark_config() {
  return BenchmarkConfig{};
}

std::vector<Arrival> make_arrival_schedule(const BenchmarkConfig& config) {
  std::mt19937_64 rng(config.seed);
  std::vector<Arrival> schedule;
  std::uint64_t next_id = 1;
  append_phase(schedule, rng, LoadPhase::Steady, config.steady_rps, config.steady_duration,
               std::chrono::nanoseconds{0}, config.join_share, next_id);
  append_phase(schedule, rng, LoadPhase::Burst, config.burst_rps, config.burst_duration,
               config.steady_duration, config.join_share, next_id);
  append_phase(schedule, rng, LoadPhase::Recovery, config.recovery_rps, config.recovery_duration,
               config.steady_duration + config.burst_duration, config.join_share, next_id);
  return schedule;
}

bool counters_reconcile(const TrialSummary& summary) {
  return summary.offered == summary.accepted + summary.rejected &&
         summary.accepted == summary.completed + summary.failed;
}

TrialSummary run_policy_trial(const QueryServer& server, const BenchmarkConfig& config,
                              const std::vector<Arrival>& schedule, const std::string& policy,
                              std::size_t queue_capacity, int trial_index,
                              std::vector<RequestSample>* raw_out) {
  BoundedExecutor executor({config.worker_count, queue_capacity});
  std::vector<RequestSample> samples(schedule.size());
  std::vector<SubmitResult> inflight(schedule.size());

  const Clock::time_point origin = Clock::now();
  for (std::size_t i = 0; i < schedule.size(); ++i) {
    const Arrival& arrival = schedule[i];
    RequestSample& sample = samples[i];
    sample.policy = policy;
    sample.trial_index = trial_index;
    sample.request_id = arrival.request_id;
    sample.query_class = arrival.query_class;
    sample.phase = arrival.phase;
    sample.scheduled = origin + arrival.scheduled_offset;

    // Sleep most of the wait, then spin the last slice so generator lateness
    // stays small relative to scan service time on this laptop.
    const auto spin_from = sample.scheduled - std::chrono::microseconds(200);
    if (Clock::now() < spin_from) {
      std::this_thread::sleep_until(spin_from);
    }
    while (Clock::now() < sample.scheduled) {
    }
    sample.submitted = Clock::now();
    sample.driver_delay = sample.submitted - sample.scheduled;
    sample.generator_lateness =
        sample.driver_delay > std::chrono::nanoseconds{0} ? sample.driver_delay
                                                          : std::chrono::nanoseconds{0};

    QueryRequest request;
    request.query_class = arrival.query_class;
    request.request_id = arrival.request_id;

    SubmitHooks hooks;
    hooks.on_dequeue = [&sample](std::uint64_t) { sample.started = Clock::now(); };

    inflight[i] = executor.try_submit(
        request.request_id,
        [&server, request, &sample]() {
          QueryResponse response = server.execute(request);
          sample.completed = Clock::now();
          sample.observed_rows = response.result.num_rows();
          sample.observed_checksum = observe_result(response.result);
          return response;
        },
        std::move(hooks));

    if (inflight[i].status != SubmitStatus::Accepted) {
      sample.disposition = RequestDisposition::Rejected;
    }
  }

  Clock::time_point last_completion = origin;
  for (std::size_t i = 0; i < schedule.size(); ++i) {
    RequestSample& sample = samples[i];
    if (inflight[i].status != SubmitStatus::Accepted) {
      continue;
    }
    TerminalOutcome outcome = inflight[i].outcome.get();
    if (sample.completed.time_since_epoch().count() == 0) {
      sample.completed = Clock::now();
    }
    if (sample.started.time_since_epoch().count() == 0) {
      sample.started = sample.submitted;
    }
    sample.queue_wait = sample.started - sample.submitted;
    sample.service_time = sample.completed - sample.started;
    sample.e2e_from_scheduled = sample.completed - sample.scheduled;
    sample.e2e_from_submission = sample.completed - sample.submitted;
    if (sample.completed > last_completion) {
      last_completion = sample.completed;
    }

    if (outcome.status != TerminalStatus::Succeeded || sample.observed_rows == 0) {
      sample.disposition = RequestDisposition::Failed;
      sample.on_time = false;
      continue;
    }
    sample.disposition = RequestDisposition::Completed;
    const auto budget = sample.query_class == QueryClass::Join ? config.long_latency_budget
                                                              : config.short_latency_budget;
    sample.on_time = sample.e2e_from_scheduled <= budget;
  }

  executor.shutdown();

  TrialSummary summary;
  summary.policy = policy;
  summary.trial_index = trial_index;
  summary.queue_capacity = queue_capacity;
  fill_trial_stats(summary, samples, config, origin, last_completion);
  if (raw_out != nullptr) {
    raw_out->insert(raw_out->end(), samples.begin(), samples.end());
  }
  return summary;
}

BenchmarkReport run_benchmark(const BenchmarkConfig& config, bool keep_raw_samples) {
  BenchmarkReport report;
  report.config = config;
  report.catalog_config = CatalogConfig{};
  report.compiler = QSUL_COMPILER;
  report.build_type = QSUL_BUILD_TYPE;
  report.hardware = detect_hardware();

  const Catalog catalog = prepare_catalog(report.catalog_config);
  const QueryServer server(catalog);
  const std::vector<Arrival> schedule = make_arrival_schedule(config);

  report.short_queue.policy = "short_queue";
  report.short_queue.queue_capacity = config.short_queue_capacity;
  report.deep_queue.policy = "deep_queue";
  report.deep_queue.queue_capacity = config.deep_queue_capacity;

  for (int trial = 1; trial <= config.measured_trials; ++trial) {
    const bool short_first = (trial % 2 == 1);
    const std::string first = short_first ? "short_queue" : "deep_queue";
    const std::string second = short_first ? "deep_queue" : "short_queue";
    report.policy_order.push_back("trial " + std::to_string(trial) + ": " + first + " then " +
                                  second);

    auto run_one = [&](const std::string& policy) {
      const std::size_t capacity =
          policy == "short_queue" ? config.short_queue_capacity : config.deep_queue_capacity;
      std::vector<RequestSample>* raw = keep_raw_samples ? &report.raw_samples : nullptr;
      TrialSummary summary =
          run_policy_trial(server, config, schedule, policy, capacity, trial, raw);
      if (!counters_reconcile(summary)) {
        throw std::runtime_error("benchmark counters do not reconcile for " + policy);
      }
      if (policy == "short_queue") {
        report.short_queue.trials.push_back(summary);
      } else {
        report.deep_queue.trials.push_back(summary);
      }
    };

    run_one(first);
    run_one(second);
  }
  return report;
}

void write_benchmark_report(const BenchmarkReport& report, const std::string& summary_path,
                            const std::string& raw_path) {
  std::ofstream summary(summary_path);
  if (!summary) {
    throw std::runtime_error("failed to open summary path: " + summary_path);
  }
  summary << std::fixed << std::setprecision(3);
  summary << "Query Serving Under Load — local measurements on synthetic load\n";
  summary << "config=" << report.config.name << " seed=" << report.config.seed << '\n';
  summary << "compiler=" << report.compiler << '\n';
  summary << "build_type=" << report.build_type << '\n';
  summary << "hardware=" << report.hardware << '\n';
  summary << "workers=" << report.config.worker_count << '\n';
  summary << "short_queue_capacity=" << report.config.short_queue_capacity << '\n';
  summary << "deep_queue_capacity=" << report.config.deep_queue_capacity << '\n';
  summary << "steady_rps=" << report.config.steady_rps
          << " burst_rps=" << report.config.burst_rps
          << " recovery_rps=" << report.config.recovery_rps << '\n';
  summary << "steady_ms=" << report.config.steady_duration.count()
          << " burst_ms=" << report.config.burst_duration.count()
          << " recovery_ms=" << report.config.recovery_duration.count() << '\n';
  summary << "join_share=" << report.config.join_share << '\n';
  summary << "short_latency_budget_ms=" << to_ms(report.config.short_latency_budget) << '\n';
  summary << "long_latency_budget_ms=" << to_ms(report.config.long_latency_budget) << '\n';
  summary << "catalog scan_rows=" << report.catalog_config.scan_rows
          << " scan_seed=" << report.catalog_config.scan_seed
          << " join_rows=" << report.catalog_config.join_left_rows << "x"
          << report.catalog_config.join_right_rows
          << " join_seed=" << report.catalog_config.join_seed << '\n';
  summary << "timing: e2e starts at scheduled arrival; driver_delay = submission - scheduled; "
             "queue_wait = start - submission; service = completion - start\n";
  summary << "service includes query execution and result materialization; fixture prep and "
             "output formatting are excluded\n";
  summary << "on_time uses scheduled-arrival e2e; rejections and failures count against the "
             "offered denominator\n";
  summary << "policy_order:\n";
  for (const auto& line : report.policy_order) {
    summary << "  " << line << '\n';
  }

  auto write_policy = [&](const PolicyAggregate& policy) {
    summary << "policy=" << policy.policy << " queue_capacity=" << policy.queue_capacity
            << " trials=" << policy.trials.size() << '\n';
    for (const auto& trial : policy.trials) {
      write_trial(summary, trial);
    }
    const LatencyStats short_e2e = median_of_trials(policy.trials, &TrialSummary::short_e2e);
    const LatencyStats long_e2e = median_of_trials(policy.trials, &TrialSummary::long_e2e);
    summary << "median_across_trials short_e2e p50_ms=" << short_e2e.p50_ms
            << " p95_ms=" << short_e2e.p95_ms << " p99_ms=" << short_e2e.p99_ms << '\n';
    summary << "median_across_trials long_e2e p50_ms=" << long_e2e.p50_ms
            << " p95_ms=" << long_e2e.p95_ms << " p99_ms=" << long_e2e.p99_ms << '\n';
    summary << "median_across_trials rejection_rate="
            << median_metric(policy.trials, &TrialSummary::rejection_rate) << '\n';
    summary << "median_across_trials on_time_completions_per_second="
            << median_metric(policy.trials, &TrialSummary::on_time_completions_per_second)
            << '\n';
    summary << "median_across_trials on_time_fraction_of_offered="
            << median_metric(policy.trials, &TrialSummary::on_time_fraction_of_offered) << '\n';
  };

  write_policy(report.short_queue);
  write_policy(report.deep_queue);

  if (!raw_path.empty()) {
    std::ofstream raw(raw_path);
    if (!raw) {
      throw std::runtime_error("failed to open raw path: " + raw_path);
    }
    raw << std::fixed << std::setprecision(3);
    raw << "policy,trial,request_id,class,phase,disposition,generator_lateness_ms,driver_delay_ms,"
           "queue_wait_ms,service_ms,e2e_scheduled_ms,e2e_submission_ms,observed_rows,"
           "checksum,on_time\n";
    for (const auto& sample : report.raw_samples) {
      raw << sample.policy << ',' << sample.trial_index << ',' << sample.request_id << ','
          << to_string(sample.query_class) << ','
          << to_string(sample.phase) << ',' << to_string(sample.disposition) << ','
          << to_ms(sample.generator_lateness) << ',' << to_ms(sample.driver_delay) << ','
          << to_ms(sample.queue_wait) << ',' << to_ms(sample.service_time) << ','
          << to_ms(sample.e2e_from_scheduled) << ',' << to_ms(sample.e2e_from_submission) << ','
          << sample.observed_rows << ',' << sample.observed_checksum << ','
          << (sample.on_time ? 1 : 0) << '\n';
    }
  }
}

}  // namespace qsul
