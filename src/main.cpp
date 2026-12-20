#include "qsul/catalog.hpp"
#include "qsul/known_answer.hpp"
#include "qsul/server.hpp"
#include "qsul/types.hpp"

#include "rqe/compare.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>

#ifndef QSUL_RQE_GIT_TAG
#define QSUL_RQE_GIT_TAG "unknown"
#endif

namespace {

void print_help() {
  std::cout
      << "qsul — local query-serving demo over relational-query-engine\n"
      << "\n"
      << "Pinned engine revision: " << QSUL_RQE_GIT_TAG << "\n"
      << "\n"
      << "Usage:\n"
      << "  qsul demo              Run both query classes after fixture prep\n"
      << "  qsul request scan|join Serve one in-process request\n"
      << "  qsul check             Run known-answer fixtures\n"
      << "  qsul --help\n"
      << "\n"
      << "Query classes:\n"
      << "  scan  scan → filter(payload < threshold) → project(id, payload)\n"
      << "  join  scan → filter(left.payload >= threshold) → equijoin(id) → project\n"
      << "\n"
      << "Fixture generation is outside request timing. Shared tables are immutable;\n"
      << "each request keeps operator state local to the call.\n";
}

void print_preview(const rqe::Table& table, std::size_t limit = 5) {
  const std::size_t n = std::min(limit, table.num_rows());
  for (const auto& name : table.schema().columns()) {
    std::cout << name << '\t';
  }
  std::cout << '\n';
  for (std::size_t i = 0; i < n; ++i) {
    for (rqe::Value v : table.rows()[i]) {
      std::cout << v << '\t';
    }
    std::cout << '\n';
  }
  if (table.num_rows() > n) {
    std::cout << "... (" << (table.num_rows() - n) << " more rows)\n";
  }
}

double millis(std::chrono::nanoseconds ns) {
  return std::chrono::duration<double, std::milli>(ns).count();
}

int run_check() {
  int failures = 0;
  for (const auto& c : qsul::collect_known_answer_cases()) {
    const auto diff = rqe::compare_tables(c.expected, c.actual);
    if (!diff.equal) {
      std::cerr << "FAIL " << c.name << ": " << diff.message << '\n';
      ++failures;
    } else {
      std::cout << "PASS " << c.name << " (" << c.actual.num_rows()
                << " rows, contents and multiplicities match)\n";
    }
  }
  return failures == 0 ? 0 : 1;
}

int run_demo(bool scan, bool join) {
  const auto prep_start = std::chrono::steady_clock::now();
  qsul::Catalog catalog = qsul::prepare_catalog();
  const auto prep_elapsed = std::chrono::steady_clock::now() - prep_start;

  qsul::QueryServer server(std::move(catalog));
  std::cout << "Prepared immutable catalog in " << millis(prep_elapsed) << " ms\n";
  std::cout << "  scan rows=" << server.catalog().scan_table->num_rows()
            << " seed=" << server.catalog().scan_seed
            << " digest=" << server.catalog().scan_digest << '\n';
  std::cout << "  join left=" << server.catalog().join_left->num_rows()
            << " right=" << server.catalog().join_right->num_rows()
            << " seed=" << server.catalog().join_seed
            << " algo=" << rqe::to_string(server.catalog().join_algorithm)
            << " digest=" << server.catalog().join_digest << '\n';
  std::cout << "Fixture prep is excluded from the request times below.\n\n";

  auto serve = [&](qsul::QueryClass query_class, std::uint64_t id) {
    qsul::QueryRequest request;
    request.query_class = query_class;
    request.request_id = id;
    const qsul::QueryResponse response = server.execute(request);
    std::cout << "request " << response.request_id << " class=" << qsul::to_string(query_class)
              << " rows=" << response.result.num_rows()
              << " elapsed_ms=" << millis(response.elapsed) << '\n';
    print_preview(response.result);
    std::cout << '\n';
    return response;
  };

  qsul::QueryResponse scan_response;
  qsul::QueryResponse join_response;
  if (scan) {
    scan_response = serve(qsul::QueryClass::ScanFilterProject, 1);
  }
  if (join) {
    join_response = serve(qsul::QueryClass::Join, 2);
  }
  if (scan && join) {
    std::cout << "class separation: join_ms/scan_ms="
              << (millis(join_response.elapsed) /
                  std::max(millis(scan_response.elapsed), 1e-9))
              << '\n';
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_help();
    return 2;
  }

  const std::string cmd = argv[1];
  try {
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
      print_help();
      return 0;
    }
    if (cmd == "check") {
      return run_check();
    }
    if (cmd == "demo") {
      return run_demo(true, true);
    }
    if (cmd == "request") {
      if (argc < 3) {
        std::cerr << "request requires scan|join\n";
        return 2;
      }
      const qsul::QueryClass query_class = qsul::parse_query_class(argv[2]);
      return run_demo(query_class == qsul::QueryClass::ScanFilterProject,
                      query_class == qsul::QueryClass::Join);
    }
    std::cerr << "unknown command: " << cmd << '\n';
    print_help();
    return 2;
  } catch (const std::exception& ex) {
    std::cerr << "error: " << ex.what() << '\n';
    return 1;
  }
}
