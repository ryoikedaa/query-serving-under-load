#include "qsul/known_answer.hpp"

#include "rqe/operators.hpp"
#include "rqe/schema.hpp"
#include "rqe/sqlite_oracle.hpp"

#include <sqlite3.h>

#include <stdexcept>
#include <string>

namespace qsul {
namespace {

void sqlite_check(int rc, sqlite3* db, const char* what) {
  if (rc != SQLITE_OK && rc != SQLITE_DONE && rc != SQLITE_ROW) {
    const char* msg = db ? sqlite3_errmsg(db) : "sqlite error";
    throw std::runtime_error(std::string(what) + ": " + msg);
  }
}

}  // namespace

rqe::Table scan_known_answer_input() {
  // Two distinct rows share (id=2, payload=20) after projection of those columns
  // is not needed; projecting payload after the filter creates duplicate 20s.
  return rqe::Table(rqe::Schema({"id", "payload"}),
                    {rqe::Row{1, 10}, rqe::Row{2, 20}, rqe::Row{3, 20}, rqe::Row{4, 5},
                     rqe::Row{5, 40}, rqe::Row{6, 20}});
}

rqe::Table scan_known_answer_expected() {
  // filter payload < 30 keeps ids 1,2,3,4,6. Projecting payload yields:
  // 10, 20, 20, 5, 20  — payload 20 appears three times.
  return rqe::Table(rqe::Schema({"payload"}),
                    {rqe::Row{10}, rqe::Row{20}, rqe::Row{20}, rqe::Row{5}, rqe::Row{20}});
}

rqe::Table scan_known_answer_actual() {
  const rqe::Table input = scan_known_answer_input();
  rqe::Table scanned = rqe::scan(input);
  rqe::Table filtered = rqe::filter(scanned, "payload", rqe::CompareOp::Lt, 30);
  return rqe::project(filtered, {"payload"});
}

rqe::QueryPlan join_known_answer_plan(rqe::JoinAlgorithm algorithm) {
  rqe::QueryPlan plan;
  // Repeated key 7 on both sides, plus identical left rows, so the join
  // emits duplicate projected tuples.
  plan.left = rqe::Table(rqe::Schema({"id", "payload"}),
                         {rqe::Row{7, 100}, rqe::Row{7, 100}, rqe::Row{7, 101},
                          rqe::Row{8, 200}});
  plan.right = rqe::Table(rqe::Schema({"id", "payload"}),
                          {rqe::Row{7, 300}, rqe::Row{7, 301}, rqe::Row{9, 400}});
  plan.left_key = "id";
  plan.right_key = "id";
  plan.left_filter = rqe::FilterPred{"payload", rqe::CompareOp::Ge, 100};
  plan.project_columns = {"l_id", "l_payload", "r_id", "r_payload"};
  plan.algorithm = algorithm;
  return plan;
}

rqe::Table join_known_answer_expected() {
  // Left key 7 rows that pass payload >= 100:
  //   (7,100) twice and (7,101) once.
  // Right key 7 rows: (7,300) and (7,301).
  // Nested-loop / hash both preserve multiplicity: (7,100,7,300) and
  // (7,100,7,301) each appear twice; (7,101,7,300) and (7,101,7,301) once.
  return rqe::Table(
      rqe::Schema({"l_id", "l_payload", "r_id", "r_payload"}),
      {rqe::Row{7, 100, 7, 300}, rqe::Row{7, 100, 7, 301}, rqe::Row{7, 100, 7, 300},
       rqe::Row{7, 100, 7, 301}, rqe::Row{7, 101, 7, 300}, rqe::Row{7, 101, 7, 301}});
}

rqe::Table join_known_answer_actual(rqe::JoinAlgorithm algorithm) {
  return rqe::execute(join_known_answer_plan(algorithm));
}

rqe::Table sqlite_scan_known_answer_reference() {
  sqlite3* db = nullptr;
  if (sqlite3_open(":memory:", &db) != SQLITE_OK) {
    throw std::runtime_error("failed to open in-memory SQLite database");
  }

  auto close = [&]() {
    if (db) {
      sqlite3_close(db);
      db = nullptr;
    }
  };

  try {
    sqlite_check(sqlite3_exec(db, "CREATE TABLE scan_t(id INTEGER NOT NULL, payload INTEGER NOT NULL);",
                              nullptr, nullptr, nullptr),
                 db, "create scan_t");

    sqlite3_stmt* insert = nullptr;
    sqlite_check(sqlite3_prepare_v2(db, "INSERT INTO scan_t(id, payload) VALUES(?1, ?2);", -1,
                                    &insert, nullptr),
                 db, "prepare scan insert");
    const rqe::Table input = scan_known_answer_input();
    for (const auto& row : input.rows()) {
      sqlite3_reset(insert);
      sqlite3_clear_bindings(insert);
      sqlite_check(sqlite3_bind_int64(insert, 1, row[0]), db, "bind scan id");
      sqlite_check(sqlite3_bind_int64(insert, 2, row[1]), db, "bind scan payload");
      if (sqlite3_step(insert) != SQLITE_DONE) {
        sqlite3_finalize(insert);
        throw std::runtime_error("scan fixture insert failed");
      }
    }
    sqlite3_finalize(insert);

    sqlite3_stmt* query = nullptr;
    sqlite_check(sqlite3_prepare_v2(db, "SELECT payload FROM scan_t WHERE payload < 30;", -1,
                                    &query, nullptr),
                 db, "prepare scan reference");

    rqe::Table out(rqe::Schema({"payload"}));
    while (true) {
      const int rc = sqlite3_step(query);
      if (rc == SQLITE_DONE) {
        break;
      }
      if (rc != SQLITE_ROW) {
        sqlite3_finalize(query);
        throw std::runtime_error("scan reference step failed");
      }
      out.add_row(rqe::Row{sqlite3_column_int64(query, 0)});
    }
    sqlite3_finalize(query);
    close();
    return out;
  } catch (...) {
    close();
    throw;
  }
}

std::vector<KnownAnswerCase> collect_known_answer_cases() {
  std::vector<KnownAnswerCase> cases;
  cases.push_back(KnownAnswerCase{"scan_filter_project", scan_known_answer_expected(),
                                  scan_known_answer_actual()});
  cases.push_back(KnownAnswerCase{"scan_filter_project_sqlite", scan_known_answer_expected(),
                                  sqlite_scan_known_answer_reference()});
  cases.push_back(KnownAnswerCase{"join_nested_loop", join_known_answer_expected(),
                                  join_known_answer_actual(rqe::JoinAlgorithm::NestedLoop)});
  cases.push_back(KnownAnswerCase{"join_hash", join_known_answer_expected(),
                                  join_known_answer_actual(rqe::JoinAlgorithm::Hash)});
  cases.push_back(KnownAnswerCase{
      "join_sqlite_oracle", join_known_answer_expected(),
      rqe::sqlite_execute_reference(join_known_answer_plan(rqe::JoinAlgorithm::Hash))});
  return cases;
}

}  // namespace qsul
