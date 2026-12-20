#pragma once

#include "rqe/table.hpp"
#include "rqe/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace qsul {

/// Immutable shared inputs. Tables are prepared once, before any request timing.
struct Catalog {
  std::shared_ptr<const rqe::Table> scan_table;
  std::shared_ptr<const rqe::Table> join_left;
  std::shared_ptr<const rqe::Table> join_right;

  std::uint64_t scan_seed = 0;
  std::uint64_t join_seed = 0;
  std::int64_t scan_payload_lt = 0;
  std::int64_t join_left_payload_ge = 0;
  rqe::JoinAlgorithm join_algorithm = rqe::JoinAlgorithm::NestedLoop;

  std::string scan_digest;
  std::string join_digest;
};

struct CatalogConfig {
  std::uint64_t scan_seed = 20261220;
  std::size_t scan_rows = 25000;
  std::int64_t scan_payload_span = 1000;
  std::int64_t scan_payload_lt = 400;

  std::uint64_t join_seed = 20260314;
  std::size_t join_left_rows = 4500;
  std::size_t join_right_rows = 4500;
  std::size_t join_key_domain = 400;
  std::int64_t join_payload_span = 1000;
  std::int64_t join_left_payload_ge = 200;
  rqe::JoinAlgorithm join_algorithm = rqe::JoinAlgorithm::NestedLoop;
};

/// Build fixed-seed synthetic tables. Call this outside the request path.
[[nodiscard]] Catalog prepare_catalog(const CatalogConfig& config = CatalogConfig{});

}  // namespace qsul
