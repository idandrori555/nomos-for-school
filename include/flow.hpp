#pragma once

// Flow engine for the Nomos visual builder.
// GUI (examples/public/builder.html) produces Flow JSON, this module
// stores it (data/flows.json) and executes it with the same
// Request/Response objects as hand-written app.get() handlers.

#include "http.hpp"
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nomos::flow
{

struct FlowBlock
{
  // Chain (continue): "log" | "hash" | "auth" | "counter" | "kvSet" | "kvGet"
  //   | "delay" | "time" | "random" | "requireQuery" | "requireHeader"
  // Terminal (send + stop): "respond" | "json" | "file" | "redirect" | "echo"
  // "auth"/"requireQuery"/"requireHeader" continue on success, send 4xx and stop on failure.
  std::string type;
  std::unordered_map<std::string, std::string> props;
};

struct Flow
{
  std::string id;
  std::string method; // "GET", "POST", "ALL", ...
  std::string path;   // e.g. "/hello/:name"
  std::vector<FlowBlock> blocks;
};

class FlowStore
{
public:
  bool save(Flow flow);
  std::vector<Flow> list() const;
  bool remove(const std::string &id);

  // Finds first flow whose method+path matches. Fills out_params like App::match_route.
  std::optional<Flow> find_match(std::string_view method, std::string_view path,
                                 std::unordered_map<std::string, std::string> &out_params) const noexcept;

  std::string to_json() const;

  // Tries several relative locations so it works whether CWD is
  // repo root, examples/, or build/.
  bool load_default() noexcept;
  bool save_default() const noexcept;
  bool load_from_file(std::string_view fs_path) noexcept;
  bool save_to_file(std::string_view fs_path) const noexcept;

  // Parses the GUI's JSON: {"id":..,"trigger":{"method":..,"path":..},"blocks":[{...}]}
  // Also accepts flat {"id":..,"method":..,"path":..,"blocks":[...]}.
  // Returns nullopt on malformed input (never throws).
  static std::optional<Flow> parse_json(std::string_view body) noexcept;
  static std::vector<Flow> parse_many(std::string_view body) noexcept;

private:
  mutable std::mutex m_mutex;
  std::vector<Flow> m_flows;

  static bool match_route(std::string_view pattern, std::string_view path,
                          std::unordered_map<std::string, std::string> &out_params) noexcept;
};

class FlowExecutor
{
public:
  // Replaces {{params.name}}, {{query.x}}, {{method}}, {{path}}, {{body}},
  // plus {{vars.name}} / {{hash}} / {{counter.name}} from earlier blocks.
  static std::string render_template(std::string_view tmpl, const http::Request &req,
                                     const std::unordered_map<std::string, std::string> &params,
                                     const std::unordered_map<std::string, std::string> &vars = {}) noexcept;

  // Runs blocks in order. Terminal blocks (respond/json/file/redirect/echo) send and stop.
  // Chain blocks continue; guards (auth/requireQuery/requireHeader) stop
  // with 4xx when the check fails.
  static void execute(const Flow &flow, const http::Request &req, http::Response &res,
                      const std::unordered_map<std::string, std::string> &params) noexcept;

  // SHA-256 hex of input (no deps, for the "hash" block + school crypto demo).
  static std::string sha256_hex(std::string_view input) noexcept;
};

} // namespace nomos::flow
