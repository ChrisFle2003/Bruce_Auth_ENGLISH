#pragma once
#include "bruce/types.hpp"
#include <vector>

namespace bruce::core {

// Immutable state: values never change after creation.
struct State {
  state_id_t id{};
  core_id_t core_id{}; // Optional grouping, can be 0 if unused
  std::vector<val_t> vec;
};

}
