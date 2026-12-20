#include "qsul/benchmark.hpp"

#include <cstring>
#include <iostream>
#include <string>

namespace {

void print_help() {
  std::cout
      << "qsul_overload — open-loop queue-capacity benchmark\n"
      << "\n"
      << "Usage:\n"
      << "  qsul_overload --smoke [--summary PATH] [--raw PATH]\n"
      << "  qsul_overload --measure [--summary PATH] [--raw PATH]\n"
      << "  qsul_overload --help\n"
      << "\n"
      << "Default measure outputs:\n"
      << "  results/overload_summary.txt\n"
      << "  results/overload_raw.csv\n"
      << "\n"
      << "Smoke uses a short synthetic schedule and one trial per policy.\n"
      << "Measure uses the published calibrated configuration and five trials.\n";
}

}  // namespace

int main(int argc, char** argv) {
  bool smoke = false;
  bool measure = false;
  std::string summary_path;
  std::string raw_path;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      print_help();
      return 0;
    }
    if (arg == "--smoke") {
      smoke = true;
      continue;
    }
    if (arg == "--measure") {
      measure = true;
      continue;
    }
    if (arg == "--summary" || arg == "--raw") {
      if (i + 1 >= argc) {
        std::cerr << arg << " requires a path\n";
        return 2;
      }
      if (arg == "--summary") {
        summary_path = argv[++i];
      } else {
        raw_path = argv[++i];
      }
      continue;
    }
    std::cerr << "unknown argument: " << arg << '\n';
    print_help();
    return 2;
  }

  if (smoke == measure) {
    print_help();
    return 2;
  }

  try {
    const qsul::BenchmarkConfig config =
        smoke ? qsul::smoke_benchmark_config() : qsul::measure_benchmark_config();
    if (summary_path.empty()) {
      summary_path = smoke ? "results/overload_smoke_summary.txt" : "results/overload_summary.txt";
    }
    if (raw_path.empty()) {
      raw_path = smoke ? "results/overload_smoke_raw.csv" : "results/overload_raw.csv";
    }
    const qsul::BenchmarkReport report = qsul::run_benchmark(config, true);
    qsul::write_benchmark_report(report, summary_path, raw_path);
    std::cout << "wrote " << summary_path << " and " << raw_path << '\n';
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "error: " << ex.what() << '\n';
    return 1;
  }
}
