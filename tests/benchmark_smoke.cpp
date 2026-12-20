#include "qsul/benchmark.hpp"
#include "qsul/catalog.hpp"
#include "qsul/server.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool cond, const std::string& msg) {
  if (!cond) {
    std::cerr << "FAIL: " << msg << '\n';
    ++failures;
  } else {
    std::cout << "PASS: " << msg << '\n';
  }
}

}  // namespace

int main() {
  const qsul::BenchmarkConfig config = qsul::smoke_benchmark_config();
  const auto schedule = qsul::make_arrival_schedule(config);
  expect(!schedule.empty(), "smoke schedule is non-empty");
  expect(schedule.front().request_id == 1, "schedule ids start at 1");

  bool saw_steady = false;
  bool saw_burst = false;
  bool saw_recovery = false;
  bool saw_scan = false;
  bool saw_join = false;
  for (const auto& arrival : schedule) {
    saw_steady = saw_steady || arrival.phase == qsul::LoadPhase::Steady;
    saw_burst = saw_burst || arrival.phase == qsul::LoadPhase::Burst;
    saw_recovery = saw_recovery || arrival.phase == qsul::LoadPhase::Recovery;
    saw_scan = saw_scan || arrival.query_class == qsul::QueryClass::ScanFilterProject;
    saw_join = saw_join || arrival.query_class == qsul::QueryClass::Join;
  }
  expect(saw_steady && saw_burst && saw_recovery, "smoke schedule has steady, burst, and recovery");
  expect(saw_scan && saw_join, "smoke schedule offers both query classes");

  const qsul::QueryServer server(qsul::prepare_catalog());
  std::vector<qsul::RequestSample> short_raw;
  std::vector<qsul::RequestSample> deep_raw;
  const qsul::TrialSummary short_trial = qsul::run_policy_trial(
      server, config, schedule, "short_queue", config.short_queue_capacity, 1, &short_raw);
  const qsul::TrialSummary deep_trial = qsul::run_policy_trial(
      server, config, schedule, "deep_queue", config.deep_queue_capacity, 1, &deep_raw);

  expect(qsul::counters_reconcile(short_trial), "short-queue counters reconcile");
  expect(qsul::counters_reconcile(deep_trial), "deep-queue counters reconcile");
  expect(short_trial.offered == schedule.size(), "short-queue offered count matches schedule");
  expect(deep_trial.offered == schedule.size(), "deep-queue offered count matches schedule");
  expect(short_raw.size() == schedule.size(), "short-queue recorded every offered request");
  expect(deep_raw.size() == schedule.size(), "deep-queue recorded every offered request");
  expect(short_trial.completed > 0, "short-queue completed at least one real query");
  expect(deep_trial.completed > 0, "deep-queue completed at least one real query");
  expect(short_trial.checksum_sink != 0 || short_trial.completed == 0,
         "short-queue observed completed query results");
  expect(deep_trial.checksum_sink != 0 || deep_trial.completed == 0,
         "deep-queue observed completed query results");

  std::size_t short_completed_rows = 0;
  for (const auto& sample : short_raw) {
    if (sample.disposition == qsul::RequestDisposition::Completed) {
      expect(sample.observed_rows > 0, "completed short-queue sample observed result rows");
      expect(sample.completed >= sample.started, "completed sample has start and completion");
      ++short_completed_rows;
    }
    if (sample.disposition == qsul::RequestDisposition::Rejected) {
      expect(sample.observed_rows == 0, "rejected sample has no observed result");
    }
  }
  expect(short_completed_rows == short_trial.completed,
         "short-queue completed samples match the completed counter");

  const qsul::BenchmarkReport report = qsul::run_benchmark(config, false);
  expect(report.short_queue.trials.size() == 1, "smoke report has one short-queue trial");
  expect(report.deep_queue.trials.size() == 1, "smoke report has one deep-queue trial");
  expect(qsul::counters_reconcile(report.short_queue.trials.front()),
         "smoke report short-queue counters reconcile");
  expect(qsul::counters_reconcile(report.deep_queue.trials.front()),
         "smoke report deep-queue counters reconcile");

  if (failures != 0) {
    std::cerr << failures << " benchmark smoke check(s) failed\n";
    return 1;
  }
  std::cout << "all benchmark smoke checks passed\n";
  return 0;
}
