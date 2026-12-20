#pragma once

#include "rqe/plan.hpp"
#include "rqe/table.hpp"

#include <string>
#include <vector>

namespace qsul {

struct KnownAnswerCase {
  std::string name;
  rqe::Table expected;
  rqe::Table actual;
};

[[nodiscard]] rqe::Table scan_known_answer_input();
[[nodiscard]] rqe::Table scan_known_answer_expected();
[[nodiscard]] rqe::Table scan_known_answer_actual();

[[nodiscard]] rqe::QueryPlan join_known_answer_plan(rqe::JoinAlgorithm algorithm);
[[nodiscard]] rqe::Table join_known_answer_expected();
[[nodiscard]] rqe::Table join_known_answer_actual(rqe::JoinAlgorithm algorithm);

/// SQLite reference for the scan/filter/project fixture. The engine oracle is
/// join-plan only, so this check uses SQLite directly for the scan class.
[[nodiscard]] rqe::Table sqlite_scan_known_answer_reference();

[[nodiscard]] std::vector<KnownAnswerCase> collect_known_answer_cases();

}  // namespace qsul
