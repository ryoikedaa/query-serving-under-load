#include "qsul/server.hpp"

#include "rqe/operators.hpp"
#include "rqe/plan.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace qsul {

rqe::Table run_scan_filter_project(const rqe::Table& input, rqe::Value payload_lt) {
  rqe::Table scanned = rqe::scan(input);
  rqe::Table filtered = rqe::filter(scanned, "payload", rqe::CompareOp::Lt, payload_lt);
  return rqe::project(filtered, {"id", "payload"});
}

rqe::Table run_join_query(const rqe::Table& left, const rqe::Table& right,
                          rqe::Value left_payload_ge, rqe::JoinAlgorithm algorithm) {
  rqe::QueryPlan plan;
  plan.left = left;
  plan.right = right;
  plan.left_key = "id";
  plan.right_key = "id";
  plan.left_filter = rqe::FilterPred{"payload", rqe::CompareOp::Ge, left_payload_ge};
  plan.project_columns = {"l_id", "l_payload", "r_id", "r_payload"};
  plan.algorithm = algorithm;
  return rqe::execute(plan);
}

QueryServer::QueryServer(Catalog catalog) : catalog_(std::move(catalog)) {
  if (!catalog_.scan_table || !catalog_.join_left || !catalog_.join_right) {
    throw std::invalid_argument("catalog tables must be prepared before serving");
  }
}

QueryResponse QueryServer::execute(const QueryRequest& request) const {
  const auto start = std::chrono::steady_clock::now();

  QueryResponse response;
  response.request_id = request.request_id;
  response.query_class = request.query_class;

  switch (request.query_class) {
    case QueryClass::ScanFilterProject:
      response.result =
          run_scan_filter_project(*catalog_.scan_table, catalog_.scan_payload_lt);
      break;
    case QueryClass::Join:
      response.result = run_join_query(*catalog_.join_left, *catalog_.join_right,
                                       catalog_.join_left_payload_ge,
                                       catalog_.join_algorithm);
      break;
  }

  response.elapsed = std::chrono::steady_clock::now() - start;
  return response;
}

}  // namespace qsul
