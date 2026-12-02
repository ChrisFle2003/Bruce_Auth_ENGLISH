#include "bruce/io/project.hpp"
#include "bruce/io/minijson.hpp"
#include <stdexcept>
#include <fstream>
#include <algorithm>
#include <filesystem>

namespace bruce::io {

static std::string join_path(const std::string& a, const std::string& b){
#ifdef _WIN32
  const char sep='\\';
#else
  const char sep='/';
#endif
  if(!a.empty() && a.back()==sep) return a+b;
  return a + sep + b;
}

static void validate_project_meta(const std::string& project_dir){
  const std::string ver = join_path(join_path(project_dir, "meta"), "schema_version.txt");
  std::ifstream in(ver, std::ios::binary);
  if (!in.good()) {
    // Recommended but optional for now
    return;
  }
  std::string s;
  std::getline(in, s);
  const std::string expected = "bruce_v4_project_v1";
  if (s != expected) {
    throw std::runtime_error("meta/schema_version.txt mismatch (expected '" + expected + "')");
  }
}

static bruce::io::View2DConfig load_view2d_optional(const std::string& project_dir, const bruce::core::AxisRegistry& axes){
  bruce::io::View2DConfig cfg;
  const std::string path = join_path(join_path(project_dir, "meta"), "viewer.json");
  std::ifstream test(path, std::ios::binary);
  if (!test.good()) {
    // default: axis 0 vs axis 1 (if available)
    cfg.x_axis = 0;
    cfg.y_axis = (axes.n > 1) ? 1 : 0;
    cfg.grid = 5;
    return cfg;
  }
  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  if (root.type != Value::Type::Object) throw std::runtime_error("meta/viewer.json: must be object");

  if (root.o.find("x_axis") != root.o.end()) cfg.x_axis = (bruce::dim_t)root.at("x_axis").i;
  if (root.o.find("y_axis") != root.o.end()) cfg.y_axis = (bruce::dim_t)root.at("y_axis").i;
  if (root.o.find("grid") != root.o.end()) cfg.grid = (std::uint32_t)root.at("grid").i;

  if (cfg.grid == 0) cfg.grid = 5;
  if (cfg.x_axis >= axes.n || cfg.y_axis >= axes.n) throw std::runtime_error("meta/viewer.json: axis index out of range");
  return cfg;
}

static bruce::core::OwnedAxes load_axes(const std::string& path){
  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  auto scale = root.at("scale");
  int smin = (int)scale.at("min").i;
  int smax = (int)scale.at("max").i;
  auto axes_arr = root.at("axes");
  if (axes_arr.type != Value::Type::Array) throw std::runtime_error("axes.json: axes must be array");

  std::size_t n = axes_arr.a.size();
  if (n == 0) throw std::runtime_error("axes.json: no axes");

  bruce::core::OwnedAxes ax;
  ax.minv.assign(n, (bruce::val_t)smin);
  ax.maxv.assign(n, (bruce::val_t)smax);
  ax.max_abs.resize(n);
  ax.labels.resize(n);

  int ma = std::max(std::abs(smin), std::abs(smax));
  for (std::size_t i=0;i<n;++i){
    auto& a = axes_arr.a[i];
    ax.labels[i].negative = a.at("negative").s;
    ax.labels[i].positive = a.at("positive").s;
    ax.max_abs[i] = (bruce::val_t)ma;
  }
  return ax;
}

static void load_cores_optional(const std::string& path, std::unordered_map<bruce::core_id_t, std::string>& out){
  out.clear();
  std::ifstream test(path, std::ios::binary);
  if (!test.good()) return;

  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  auto arr = root.at("cores");
  if (arr.type != Value::Type::Array) throw std::runtime_error("cores.json: cores must be array");
  for (auto& c : arr.a){
    bruce::core_id_t id = (bruce::core_id_t)c.at("id").i;
    std::string name = c.at("name").s;
    out[id] = std::move(name);
  }
}

static void load_states_file(const std::string& path, const bruce::core::AxisRegistry& axes, bruce::core::StateStore& store){
  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  auto arr = root.at("states");
  if (arr.type != Value::Type::Array) throw std::runtime_error("states json: states must be array");

  for (auto& s : arr.a){
    bruce::state_id_t id = 0;
    if (s.o.find("id") != s.o.end()) id = (bruce::state_id_t)s.at("id").i;

    bruce::core_id_t core_id = (bruce::core_id_t)s.at("core_id").i;
    auto vec_arr = s.at("vector");
    if (vec_arr.type != Value::Type::Array) throw std::runtime_error("state.vector must be array");
    if (vec_arr.a.size() != axes.n) throw std::runtime_error("state.vector length mismatch axes");

    std::vector<bruce::val_t> v(axes.n);
    for (bruce::dim_t i=0;i<axes.n;++i){
      int x = (int)vec_arr.a[i].i;
      v[i] = axes.clamp(i, x);
    }

    if (id != 0) {
      if (!store.insert(id, core_id, std::move(v))) {
        throw std::runtime_error("states: duplicate or non-monotonic state id");
      }
    } else {
      store.create(core_id, std::move(v));
    }
  }
}

static std::vector<std::string> load_manifest_optional(const std::string& path){
  std::ifstream test(path, std::ios::binary);
  if (!test.good()) return {};

  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  auto arr = root.at("files");
  if (arr.type != Value::Type::Array) throw std::runtime_error("manifest.json: files must be array");

  std::vector<std::string> out;
  for (auto& v : arr.a) out.push_back(v.s);
  return out;
}

static std::vector<std::string> list_json_files_deterministic(const std::string& dir, const std::string& exclude){
  namespace fs = std::filesystem;
  std::vector<std::string> files;
  if (!fs::exists(dir)) return files;

  for (auto& e : fs::directory_iterator(dir)) {
    if (!e.is_regular_file()) continue;
    auto p = e.path();
    if (p.extension() != ".json") continue;
    if (p.filename().string() == exclude) continue;
    files.push_back(p.string());
  }
  std::sort(files.begin(), files.end());
  return files;
}

static void load_rules(const std::string& path, const bruce::core::AxisRegistry& axes, bruce::core::RuleSet& rules){
  using namespace bruce::io::minijson;
  auto root = parse_file(path);
  auto arr = root.at("rules");
  if (arr.type != Value::Type::Array) throw std::runtime_error("rules json: rules must be array");

  for (auto& r : arr.a){
    bruce::core::Rule rule;
    rule.id = (bruce::rule_id_t)r.at("id").i;
    rule.name = r.at("name").s;
    auto mad = r.at("max_abs_delta");
    if (mad.type != Value::Type::Array) throw std::runtime_error("rule.max_abs_delta must be array");
    if (mad.a.size() != axes.n) throw std::runtime_error("rule.max_abs_delta length mismatch axes");

    rule.max_abs_delta.resize(axes.n);
    for (bruce::dim_t i=0;i<axes.n;++i){
      int x = (int)mad.a[i].i;
      if (x < 0) x = -x;
      rule.max_abs_delta[i] = (bruce::val_t)x;
    }
    rules.add(std::move(rule));
  }
}

static void apply_patches_optional(const std::string& project_dir, const bruce::core::AxisRegistry& axes, Project& p){
  const std::string patches = join_path(join_path(project_dir, "changes"), "patches.jsonl");
  std::ifstream in(patches, std::ios::binary);
  if (!in.good()) return;

  using namespace bruce::io::minijson;
  std::string line;
  while (std::getline(in, line)) {
    bool all_ws = true;
    for (char c: line) {
      if (c!=' ' && c!='\t' && c!='\r' && c!='\n') { all_ws = false; break; }
    }
    if (all_ws) continue;

    Value root = parse(line);
    const std::string op = root.at("op").s;

    if (op == "add_state") {
      bruce::state_id_t id = 0;
      if (root.o.find("id") != root.o.end()) id = (bruce::state_id_t)root.at("id").i;
      bruce::core_id_t core_id = (bruce::core_id_t)root.at("core_id").i;

      auto vec_arr = root.at("vector");
      if (vec_arr.type != Value::Type::Array) throw std::runtime_error("patch add_state: vector must be array");
      if (vec_arr.a.size() != axes.n) throw std::runtime_error("patch add_state: vector length mismatch axes");

      std::vector<bruce::val_t> v(axes.n);
      for (bruce::dim_t i=0;i<axes.n;++i){
        int x = (int)vec_arr.a[i].i;
        v[i] = axes.clamp(i, x);
      }

      if (id != 0) {
        if (!p.state_store.insert(id, core_id, std::move(v))) {
          throw std::runtime_error("patch add_state: duplicate or non-monotonic state id");
        }
      } else {
        p.state_store.create(core_id, std::move(v));
      }

    } else if (op == "add_rule") {
      bruce::core::Rule rule;
      rule.id = 0;
      if (root.o.find("id") != root.o.end()) rule.id = (bruce::rule_id_t)root.at("id").i;
      rule.name = root.at("name").s;

      auto mad = root.at("max_abs_delta");
      if (mad.type != Value::Type::Array) throw std::runtime_error("patch add_rule: max_abs_delta must be array");
      if (mad.a.size() != axes.n) throw std::runtime_error("patch add_rule: max_abs_delta length mismatch axes");

      rule.max_abs_delta.resize(axes.n);
      for (bruce::dim_t i=0;i<axes.n;++i){
        int x = (int)mad.a[i].i;
        if (x < 0) x = -x;
        rule.max_abs_delta[i] = (bruce::val_t)x;
      }

      p.rules.add(std::move(rule));

    } else {
      throw std::runtime_error("unknown patch op: " + op);
    }
  }
}

Project load_project(const std::string& project_dir){
  Project p;
  validate_project_meta(project_dir);

  p.axes = load_axes(join_path(join_path(project_dir, "axes"), "axes.json"));
  auto axes = p.axes.view();

  // Observer-only 2D view config (never used by core math)
  p.view2d = load_view2d_optional(project_dir, axes);

  load_cores_optional(join_path(join_path(project_dir, "cores"), "cores.json"), p.core_name);

  // States: manifest.json (preferred) -> states.json -> initial.json -> all json files
  const std::string states_dir = join_path(project_dir, "states");
  const std::string manifest_path = join_path(states_dir, "manifest.json");
  auto manifest = load_manifest_optional(manifest_path);

  if (!manifest.empty()) {
    for (const auto& rel : manifest) {
      load_states_file(join_path(states_dir, rel), axes, p.state_store);
    }
  } else {
    const std::string states_path = join_path(states_dir, "states.json");
    std::ifstream test(states_path, std::ios::binary);
    if (test.good()) {
      load_states_file(states_path, axes, p.state_store);
    } else {
      const std::string initial_path = join_path(states_dir, "initial.json");
      std::ifstream test2(initial_path, std::ios::binary);
      if (test2.good()) {
        load_states_file(initial_path, axes, p.state_store);
      } else {
        for (const auto& f : list_json_files_deterministic(states_dir, "manifest.json")) {
          load_states_file(f, axes, p.state_store);
        }
      }
    }
  }

  load_rules(join_path(join_path(project_dir, "rules"), "rules.json"), axes, p.rules);

  apply_patches_optional(project_dir, axes, p);
  return p;
}

} // namespace bruce::io
