#include "qsul/catalog.hpp"

#include "rqe/errors.hpp"
#include "rqe/schema.hpp"
#include "rqe/workload.hpp"

#include <random>
#include <sstream>
#include <utility>

namespace qsul {
namespace {

std::string digest_table(const rqe::Table& table, std::uint64_t seed) {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&](std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(seed);
  mix(table.num_rows());
  mix(table.num_cols());
  if (!table.empty()) {
    mix(static_cast<std::uint64_t>(table.at(0, 0)));
    mix(static_cast<std::uint64_t>(table.at(table.num_rows() - 1, table.num_cols() - 1)));
  }
  std::ostringstream oss;
  oss << std::hex << h;
  return oss.str();
}

rqe::Table make_scan_table(const CatalogConfig& config) {
  if (config.scan_payload_span <= 0) {
    throw rqe::ConfigError("scan_payload_span must be > 0");
  }
  std::mt19937_64 rng(config.scan_seed);
  std::uniform_int_distribution<std::int64_t> payload_dist(0, config.scan_payload_span - 1);
  rqe::Table table(rqe::Schema({"id", "payload"}));
  table.reserve(config.scan_rows);
  for (std::size_t i = 0; i < config.scan_rows; ++i) {
    table.add_row(rqe::Row{static_cast<rqe::Value>(i), payload_dist(rng)});
  }
  return table;
}

}  // namespace

Catalog prepare_catalog(const CatalogConfig& config) {
  Catalog catalog;
  catalog.scan_seed = config.scan_seed;
  catalog.join_seed = config.join_seed;
  catalog.scan_payload_lt = config.scan_payload_lt;
  catalog.join_left_payload_ge = config.join_left_payload_ge;
  catalog.join_algorithm = config.join_algorithm;

  rqe::Table scan = make_scan_table(config);
  catalog.scan_digest = digest_table(scan, config.scan_seed);
  catalog.scan_table = std::make_shared<const rqe::Table>(std::move(scan));

  rqe::WorkloadConfig join_cfg;
  join_cfg.seed = config.join_seed;
  join_cfg.left_rows = config.join_left_rows;
  join_cfg.right_rows = config.join_right_rows;
  join_cfg.key_domain = config.join_key_domain;
  join_cfg.distribution = rqe::KeyDistribution::Uniform;
  join_cfg.target_selectivity = 1.0;
  join_cfg.payload_span = config.join_payload_span;
  const rqe::Workload workload = rqe::generate_workload(join_cfg);

  catalog.join_digest = workload.digest;
  catalog.join_left = std::make_shared<const rqe::Table>(workload.left);
  catalog.join_right = std::make_shared<const rqe::Table>(workload.right);
  return catalog;
}

}  // namespace qsul
