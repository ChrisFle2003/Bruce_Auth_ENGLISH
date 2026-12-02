#pragma once
#include "bruce/core/axes/axis_registry.hpp"
#include "bruce/core/state/state_store.hpp"
#include "bruce/core/rules/rule_set.hpp"
#include "bruce/core/transitions/transition.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

namespace bruce::io {

// Observer-only configuration for 2D viewing/projection.
// The Bruce core never depends on this; it's used for dumps/visualization.
struct View2DConfig {
  bruce::dim_t x_axis = 0;
  bruce::dim_t y_axis = 0;
  std::uint32_t grid = 5; // 5x5 by default
};

struct Project {
  bruce::core::OwnedAxes axes;
  std::unordered_map<bruce::core_id_t, std::string> core_name; // observer-only
  View2DConfig view2d; // observer-only
  bruce::core::StateStore state_store;
  bruce::core::RuleSet rules;
  std::vector<bruce::core::Transition> transitions; // optional precomputed
};

// Loads project/axes/axes.json, project/states/initial.json, project/rules/rules.json
Project load_project(const std::string& project_dir);

// Exports runtime to a single JSON (log/backup) for humans.
void export_json(const std::string& out_path, const Project& p);

}
