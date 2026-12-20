#pragma once

#include "rqe/table.hpp"

#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace qsul {

/// Two serving classes built from operators the pinned engine actually supports.
enum class QueryClass {
  ScanFilterProject,
  Join,
};

inline const char* to_string(QueryClass query_class) {
  switch (query_class) {
    case QueryClass::ScanFilterProject:
      return "scan";
    case QueryClass::Join:
      return "join";
  }
  return "unknown";
}

inline QueryClass parse_query_class(const std::string& name) {
  if (name == "scan" || name == "scan_filter_project") {
    return QueryClass::ScanFilterProject;
  }
  if (name == "join") {
    return QueryClass::Join;
  }
  throw std::invalid_argument("unknown query class '" + name + "' (expected scan|join)");
}

struct QueryRequest {
  QueryClass query_class = QueryClass::ScanFilterProject;
  std::uint64_t request_id = 0;
};

struct QueryResponse {
  std::uint64_t request_id = 0;
  QueryClass query_class = QueryClass::ScanFilterProject;
  rqe::Table result;
  std::chrono::nanoseconds elapsed{0};
};

}  // namespace qsul
