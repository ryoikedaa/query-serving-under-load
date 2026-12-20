#pragma once

#include "qsul/catalog.hpp"
#include "qsul/types.hpp"

namespace qsul {

/// In-process serving API. Shared catalog inputs stay immutable; each call
/// allocates its own operator state and result table.
class QueryServer {
 public:
  explicit QueryServer(Catalog catalog);

  [[nodiscard]] const Catalog& catalog() const { return catalog_; }

  /// Execute one request against the prepared catalog. Timing covers query
  /// execution only; fixture generation is not included.
  [[nodiscard]] QueryResponse execute(const QueryRequest& request) const;

 private:
  Catalog catalog_;
};

[[nodiscard]] rqe::Table run_scan_filter_project(const rqe::Table& input,
                                                 rqe::Value payload_lt);
[[nodiscard]] rqe::Table run_join_query(const rqe::Table& left, const rqe::Table& right,
                                        rqe::Value left_payload_ge,
                                        rqe::JoinAlgorithm algorithm);

}  // namespace qsul
