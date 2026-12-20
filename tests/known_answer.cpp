#include "qsul/catalog.hpp"
#include "qsul/known_answer.hpp"
#include "qsul/server.hpp"
#include "qsul/types.hpp"

#include "rqe/compare.hpp"
#include "rqe/sqlite_oracle.hpp"

#include <iostream>
#include <map>
#include <string>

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

std::size_t multiplicity(const rqe::Table& table, const rqe::Row& row) {
  std::size_t n = 0;
  for (const auto& actual : table.rows()) {
    if (actual == row) {
      ++n;
    }
  }
  return n;
}

}  // namespace

int main() {
  for (const auto& c : qsul::collect_known_answer_cases()) {
    const auto diff = rqe::compare_tables(c.expected, c.actual);
    expect(diff.equal, c.name + " matches expected multiset (" + diff.message + ")");
    expect(c.actual.num_rows() == c.expected.num_rows(),
           c.name + " row count " + std::to_string(c.actual.num_rows()));
  }

  const rqe::Table scan = qsul::scan_known_answer_actual();
  expect(scan.num_rows() == 5, "scan fixture emits 5 projected rows");
  expect(multiplicity(scan, rqe::Row{20}) == 3, "scan fixture keeps payload 20 three times");
  expect(multiplicity(scan, rqe::Row{10}) == 1, "scan fixture keeps payload 10 once");
  expect(multiplicity(scan, rqe::Row{40}) == 0, "scan fixture drops payload 40");

  const rqe::Table join_nlj = qsul::join_known_answer_actual(rqe::JoinAlgorithm::NestedLoop);
  const rqe::Table join_hash = qsul::join_known_answer_actual(rqe::JoinAlgorithm::Hash);
  expect(join_nlj.num_rows() == 6, "join fixture emits 6 rows");
  expect(multiplicity(join_nlj, rqe::Row{7, 100, 7, 300}) == 2,
         "nested-loop join keeps duplicate (7,100,7,300) twice");
  expect(multiplicity(join_hash, rqe::Row{7, 100, 7, 301}) == 2,
         "hash join keeps duplicate (7,100,7,301) twice");
  expect(multiplicity(join_nlj, rqe::Row{7, 101, 7, 300}) == 1,
         "join fixture keeps (7,101,7,300) once");
  expect(rqe::compare_tables(join_nlj, join_hash).equal,
         "hash and nested-loop known-answer multisets match");

  const rqe::OracleCheck oracle =
      rqe::check_against_sqlite(qsul::join_known_answer_plan(rqe::JoinAlgorithm::Hash));
  expect(oracle.ok, "engine SQLite oracle accepts the join known-answer plan");
  expect(oracle.engine_rows == 6 && oracle.oracle_rows == 6,
         "SQLite oracle join row counts match");

  qsul::Catalog catalog = qsul::prepare_catalog();
  qsul::QueryServer server(catalog);
  const qsul::QueryResponse scan_a =
      server.execute(qsul::QueryRequest{qsul::QueryClass::ScanFilterProject, 1});
  const qsul::QueryResponse scan_b =
      server.execute(qsul::QueryRequest{qsul::QueryClass::ScanFilterProject, 2});
  expect(rqe::compare_tables(scan_a.result, scan_b.result).equal,
         "repeated scan requests return the same multiset");
  expect(scan_a.result.num_rows() > 0, "demo scan query returns rows");
  expect(scan_a.result.schema().columns() == std::vector<std::string>{"id", "payload"},
         "demo scan query projects id and payload");

  const qsul::QueryResponse join_a =
      server.execute(qsul::QueryRequest{qsul::QueryClass::Join, 3});
  const qsul::QueryResponse join_b =
      server.execute(qsul::QueryRequest{qsul::QueryClass::Join, 4});
  expect(rqe::compare_tables(join_a.result, join_b.result).equal,
         "repeated join requests return the same multiset");
  expect(join_a.result.num_rows() > 0, "demo join query returns rows");
  expect(join_a.result.schema().columns() ==
             std::vector<std::string>{"l_id", "l_payload", "r_id", "r_payload"},
         "demo join query projects the engine join schema");

  // Shared catalog tables must be unchanged after requests.
  expect(server.catalog().scan_table->num_rows() == catalog.scan_table->num_rows(),
         "scan catalog row count is unchanged after serving");
  expect(server.catalog().join_left->num_rows() == catalog.join_left->num_rows(),
         "join catalog left row count is unchanged after serving");

  if (failures != 0) {
    std::cerr << failures << " known-answer check(s) failed\n";
    return 1;
  }
  std::cout << "all known-answer checks passed\n";
  return 0;
}
