#include "flow.hpp"
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <thread>

namespace nomos::flow
{
namespace
{

// ---------------------------------------------------------------------------
// Minimal JSON helpers
//
// We deliberately avoid pulling in a JSON library for the core framework.
// These helpers only handle the small, predictable subset of JSON that the
// visual builder produces and stores (no nested arrays, no unicode escapes).
// ---------------------------------------------------------------------------

void skip_ws(std::string_view s, size_t &i) noexcept
{
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
    ++i;
}

// Reads a double-quoted JSON string starting at s[i] == '"'.
// Supports \" \\ \n \r \t escapes and leaves unknown escapes intact.
// Advances `i` past the closing quote and returns false if the input ends early.
bool parse_quoted(std::string_view s, size_t &i, std::string &out) noexcept
{
  out.clear();

  if (i >= s.size() || s[i] != '"')
    return false;

  ++i; // skip opening quote

  while (i < s.size())
  {
    char c = s[i];

    if (c == '"')
    {
      ++i; // skip closing quote
      return true;
    }

    if (c == '\\' && i + 1 < s.size())
    {
      char e = s[i + 1];

      if (e == '"')
        out.push_back('"');
      else if (e == '\\')
        out.push_back('\\');
      else if (e == 'n')
        out.push_back('\n');
      else if (e == 'r')
        out.push_back('\r');
      else if (e == 't')
        out.push_back('\t');
      else
      {
        out.push_back('\\');
        out.push_back(e);
      }

      i += 2;
      continue;
    }

    out.push_back(c);
    ++i;
  }

  return false;
}

// Escapes special characters so a value can be safely embedded in a JSON string.
std::string json_escape(std::string_view s)
{
  std::string out;
  out.reserve(s.size() + 4);

  for (char c : s)
  {
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else
      out.push_back(c);
  }

  return out;
}

// Looks up `"key": value` starting at `from` and writes the value into `out`.
// Accepts both quoted strings and bare tokens (numbers, booleans).
bool extract_string_field(std::string_view s, std::string_view key, std::string &out, size_t from = 0) noexcept
{
  std::string quoted = std::string("\"") + std::string(key) + "\"";
  size_t k = s.find(quoted, from);
  if (k == std::string_view::npos)
    return false;

  size_t colon = s.find(':', k + quoted.size());
  if (colon == std::string_view::npos)
    return false;

  size_t i = colon + 1;
  skip_ws(s, i);

  if (i < s.size() && s[i] == '"')
    return parse_quoted(s, i, out);

  // Bare token (number / true / false): read until the next delimiter.
  size_t start = i;
  while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']')
    ++i;

  size_t end = i;
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\n' || s[end - 1] == '\r'))
    --end;
  while (start < end && (s[start] == ' ' || s[start] == '\t'))
    ++start;

  out.assign(s.substr(start, end - start));
  return end > start;
}

// Finds the matching `{...}` or `[...]` range starting at the first brace/bracket
// at or after `pos`, ignoring braces that appear inside quoted strings.
bool extract_balanced(std::string_view s, size_t pos, size_t &out_start, size_t &out_end) noexcept
{
  size_t i = pos;
  skip_ws(s, i);

  if (i >= s.size() || (s[i] != '{' && s[i] != '['))
    return false;

  char open = s[i];
  char close = (open == '{') ? '}' : ']';
  bool in_str = false;
  int depth = 0;

  out_start = i;

  for (; i < s.size(); ++i)
  {
    char c = s[i];

    // Inside a string, skip escaped characters and don't count braces.
    if (in_str)
    {
      if (c == '\\')
        ++i;
      else if (c == '"')
        in_str = false;
      continue;
    }

    if (c == '"')
      in_str = true;
    else if (c == open)
      ++depth;
    else if (c == close)
    {
      --depth;
      if (depth == 0)
      {
        out_end = i + 1;
        return true;
      }
    }
  }

  return false;
}

// Small, non-throwing integer parser used for flow props like status, step, and delay ms.
// Rejects non-digits and values above 99999, returning `fallback` instead.
int safe_stoi(std::string_view s, int fallback) noexcept
{
  if (s.empty())
    return fallback;

  int sign = 1;
  size_t i = 0;

  if (s[0] == '-')
  {
    sign = -1;
    i = 1;
  }
  else if (s[0] == '+')
  {
    i = 1;
  }

  int val = 0;
  bool any = false;

  for (; i < s.size(); ++i)
  {
    if (s[i] < '0' || s[i] > '9')
      return fallback;

    any = true;
    val = val * 10 + (s[i] - '0');

    if (val > 99999)
      return fallback;
  }

  if (!any)
    return fallback;

  return sign * val;
}

// Uppercases ASCII HTTP method names (e.g. "get" -> "GET").
std::string upper_method(std::string_view m)
{
  std::string out(m);
  for (char &c : out)
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - ('a' - 'A'));
  return out;
}

// ---------------------------------------------------------------------------
// Tiny persistent key/value store (data/kv.json)
//
// Backs the `counter`, `kvSet`, and `kvGet` flow blocks. Persistence is
// best-effort across a few relative paths so it works regardless of whether
// the server is started from the repo root, examples/, or build/.
// ---------------------------------------------------------------------------
class KvStore
{
public:
  static KvStore &instance()
  {
    static KvStore kv;
    return kv;
  }

  std::string get(const std::string &key, const std::string &fallback)
  {
    ensure_loaded();

    std::lock_guard lock(m_mutex);
    auto it = m_map.find(key);
    return it != m_map.end() ? it->second : fallback;
  }

  void set(const std::string &key, const std::string &value)
  {
    // Basic guardrails so a single flow can't blow up kv.json.
    if (key.empty() || key.size() > 128 || value.size() > 8192)
      return;

    ensure_loaded();

    {
      std::lock_guard lock(m_mutex);
      m_map[key] = value;
    }

    persist();
  }

  // Atomically increments "counter.<name>" by `step`, persists it, and returns the new value.
  long long incr(const std::string &name, long long step)
  {
    ensure_loaded();

    long long next = step;

    {
      std::lock_guard lock(m_mutex);
      long long cur = 0;
      auto it = m_map.find("counter." + name);

      if (it != m_map.end())
      {
        long long v = 0;
        bool ok = true;
        const std::string &s = it->second;
        size_t i = (s.starts_with('-') || s.starts_with('+')) ? 1 : 0;

        if (i >= s.size())
          ok = false;

        for (; i < s.size() && ok; ++i)
        {
          if (s[i] < '0' || s[i] > '9')
            ok = false;
          else
            v = v * 10 + (s[i] - '0');
        }

        if (ok)
          cur = (s.starts_with('-') ? -v : v);

        next = cur + step;

        // Clamp so demo counters stay within a reasonable range.
        if (next < -999999999 || next > 999999999)
          next = cur;
      }

      m_map["counter." + name] = std::to_string(next);
    }

    persist();
    return next;
  }

private:
  std::mutex m_mutex;
  std::unordered_map<std::string, std::string> m_map;
  bool m_loaded = false;

  // Loads data/kv.json once on first access.
  void ensure_loaded()
  {
    std::lock_guard lock(m_mutex);
    if (m_loaded)
      return;

    m_loaded = true;

    const char *candidates[] = {"data/kv.json", "../data/kv.json", "../../data/kv.json", "kv.json"};

    for (auto c : candidates)
    {
      std::ifstream in(c);
      if (!in.good())
        continue;

      std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

      // Parse flat {"key": "value", ...} pairs.
      size_t i = 0;
      while (i < body.size())
      {
        size_t q1 = body.find('"', i);
        if (q1 == std::string::npos)
          break;

        size_t j = q1 + 1;
        std::string k;
        if (!parse_quoted(body, j, k))
          break;

        size_t colon = body.find(':', j);
        if (colon == std::string::npos)
          break;

        j = colon + 1;
        skip_ws(body, j);

        std::string v;
        if (j < body.size() && body[j] == '"')
        {
          if (!parse_quoted(body, j, v))
            break;
        }
        else
        {
          size_t s = j;
          while (j < body.size() && body[j] != ',' && body[j] != '}')
            ++j;
          v.assign(body.substr(s, j - s));
        }

        if (!k.empty() && k.size() <= 128 && v.size() <= 8192)
          m_map.emplace(std::move(k), std::move(v));

        i = j;
        if (m_map.size() > 512)
          break;
      }

      return;
    }
  }

  // Takes a snapshot under lock and writes the whole map back to disk.
  void persist()
  {
    std::unordered_map<std::string, std::string> snap;
    {
      std::lock_guard lock(m_mutex);
      snap = m_map;
    }

    std::string out = "{";
    bool first = true;

    for (const auto &kv : snap)
    {
      if (!first)
        out += ",";
      first = false;
      out += "\"" + json_escape(kv.first) + "\":\"" + json_escape(kv.second) + "\"";
    }

    out += "}";

    if (std::ofstream f("data/kv.json", std::ios::trunc); f.good())
    {
      f << out;
      if (f.good())
        return;
    }

    if (std::ofstream f("../data/kv.json", std::ios::trunc); f.good())
      f << out;
    else if (std::ofstream f("kv.json", std::ios::trunc); f.good())
      f << out;
  }
};

// Reads a single block object inside a flow's "blocks" array.
FlowBlock parse_block_object(std::string_view json_obj) noexcept
{
  FlowBlock block;

  std::string block_type;
  if (extract_string_field(json_obj, "type", block_type))
    block.type = block_type;

  // All props stay strings until FlowExecutor::execute() parses numbers/defaults.
  const char *keys[] = {"message", "status", "body", "json", "path", "contentType", "file",
                        "as", "token", "header", "name", "step", "key",
                        "value", "default", "url", "ms", "min", "max", "expected",
                        "format"};

  for (auto key : keys)
  {
    std::string value;
    if (extract_string_field(json_obj, key, value))
      block.props[key] = value;
  }

  if (block.type.empty())
    block.type = "log";

  // Accept "file" as an alias for "path" on file blocks.
  if (block.type == "file" && !block.props.count("path") && block.props.count("file"))
    block.props["path"] = block.props["file"];

  return block;
}

// Convenience wrapper for reading a flow block's property with a default.
std::string block_prop(const FlowBlock &b, std::string_view key, std::string_view fallback = "") noexcept
{
  auto it = b.props.find(std::string(key));
  return it != b.props.end() ? it->second : std::string(fallback);
}

} // namespace

// ---------------------------------------------------------------------------
// FlowStore
// ---------------------------------------------------------------------------

bool FlowStore::save(Flow flow)
{
  if (flow.id.empty() || flow.path.empty())
    return false;

  if (flow.method.empty())
    flow.method = "GET";
  else
    flow.method = upper_method(flow.method);

  if (flow.path.front() != '/')
    flow.path.insert(flow.path.begin(), '/');

  std::lock_guard lock(m_mutex);

  // Replace existing flow with the same id, otherwise append.
  for (auto &f : m_flows)
  {
    if (f.id == flow.id)
    {
      f = std::move(flow);
      return true;
    }
  }

  m_flows.push_back(std::move(flow));
  return true;
}

std::vector<Flow> FlowStore::list() const
{
  std::lock_guard lock(m_mutex);
  return m_flows;
}

bool FlowStore::remove(const std::string &id)
{
  std::lock_guard lock(m_mutex);

  for (auto it = m_flows.begin(); it != m_flows.end(); ++it)
  {
    if (it->id == id)
    {
      m_flows.erase(it);
      return true;
    }
  }

  return false;
}

// Same ":param" segment matching semantics as App::match_route.
bool FlowStore::match_route(std::string_view pattern, std::string_view path,
                            std::unordered_map<std::string, std::string> &out_params) noexcept
{
  out_params.clear();

  if (pattern.find(':') == std::string_view::npos)
    return pattern == path;

  auto next_segment = [](std::string_view s, size_t pos) -> std::pair<std::string_view, size_t>
  {
    if (pos >= s.size() || s[pos] != '/')
      return {{}, std::string_view::npos};

    size_t end = s.find('/', pos + 1);
    std::string_view seg = (end == std::string_view::npos) ? s.substr(pos + 1) : s.substr(pos + 1, end - (pos + 1));
    return {seg, end};
  };

  size_t pattern_pos = 0;
  size_t path_pos = 0;

  while (true)
  {
    bool pattern_done = (pattern_pos >= pattern.size());
    bool path_done = (path_pos >= path.size());

    if (pattern_done && path_done)
      return true;
    if (pattern_done != path_done)
      return false;

    auto [pattern_seg, pattern_next] = next_segment(pattern, pattern_pos);
    auto [path_seg, path_next] = next_segment(path, path_pos);

    if (pattern_seg.data() == nullptr || path_seg.data() == nullptr)
      return false;

    if (!pattern_seg.empty() && pattern_seg.front() == ':')
    {
      if (path_seg.empty() || pattern_seg.size() < 2)
        return false;

      out_params.emplace(std::string(pattern_seg.substr(1)), http::HttpParser::url_decode(path_seg));
    }
    else if (pattern_seg != path_seg)
    {
      return false;
    }

    if (pattern_next == std::string_view::npos && path_next == std::string_view::npos)
      return true;
    if ((pattern_next == std::string_view::npos) != (path_next == std::string_view::npos))
      return false;

    pattern_pos = pattern_next;
    path_pos = path_next;
  }
}

std::optional<Flow> FlowStore::find_match(std::string_view method, std::string_view path,
                                          std::unordered_map<std::string, std::string> &out_params) const noexcept
{
  out_params.clear();
  std::string m = upper_method(method);

  std::lock_guard lock(m_mutex);

  // 1. Exact matches always take priority.
  for (const auto &f : m_flows)
  {
    if ((f.method == m || f.method == "ALL") && f.path == path)
      return f;
  }

  // 2. Fall back to parameterized patterns (first registered wins).
  for (const auto &f : m_flows)
  {
    if (f.method != m && f.method != "ALL")
      continue;

    std::unordered_map<std::string, std::string> p;
    if (match_route(f.path, path, p))
    {
      out_params = p;
      return f;
    }
  }

  return std::nullopt;
}

std::string FlowStore::to_json() const
{
  std::lock_guard lock(m_mutex);

  std::string out = "[";
  bool first_flow = true;

  for (const auto &f : m_flows)
  {
    if (!first_flow)
      out += ",";
    first_flow = false;

    out += "{\"id\":\"" + json_escape(f.id) + "\",\"trigger\":{\"method\":\"" + json_escape(f.method) +
           "\",\"path\":\"" + json_escape(f.path) + "\"},\"blocks\":[";

    bool first_b = true;
    for (const auto &b : f.blocks)
    {
      if (!first_b)
        out += ",";
      first_b = false;

      out += "{\"type\":\"" + json_escape(b.type) + "\"";
      for (const auto &kv : b.props)
        out += ",\"" + json_escape(kv.first) + "\":\"" + json_escape(kv.second) + "\"";
      out += "}";
    }

    out += "]}";
  }

  out += "]";
  return out;
}

bool FlowStore::load_from_file(std::string_view fs_path) noexcept
{
  std::string path(fs_path);
  std::ifstream in(path);
  if (!in.good())
    return false;

  std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (body.empty())
    return true;

  auto flows = parse_many(body);

  // An empty file or "[]" clears flows; garbage with '{' keeps whatever we had.
  if (flows.empty() && body.find('{') != std::string::npos)
    return false;

  std::lock_guard lock(m_mutex);
  m_flows = std::move(flows);
  return true;
}

bool FlowStore::save_to_file(std::string_view fs_path) const noexcept
{
  std::string path(fs_path);
  std::ofstream out(path, std::ios::trunc);
  if (!out.good())
    return false;

  out << to_json();
  return out.good();
}

bool FlowStore::load_default() noexcept
{
  const char *candidates[] = {"data/flows.json", "../data/flows.json", "../../data/flows.json", "flows.json",
                              "examples/public/flows.json", "../examples/public/flows.json"};

  for (auto c : candidates)
  {
    std::ifstream probe(c);
    if (!probe.good())
      continue;

    std::string body((std::istreambuf_iterator<char>(probe)), std::istreambuf_iterator<char>());
    if (body.empty())
      return true;

    auto flows = parse_many(body);
    if (flows.empty() && body.find('{') == std::string::npos)
      return true;
    if (flows.empty())
      continue;

    std::lock_guard lock(m_mutex);
    m_flows = std::move(flows);
    return true;
  }

  return false;
}

bool FlowStore::save_default() const noexcept
{
  // Prefer the repo's data/ directory, fall back to the current working directory.
  if (save_to_file("data/flows.json"))
    return true;
  if (save_to_file("../data/flows.json"))
    return true;
  return save_to_file("flows.json");
}

std::optional<Flow> FlowStore::parse_json(std::string_view body) noexcept
{
  if (body.empty() || body.find('{') == std::string_view::npos)
    return std::nullopt;

  Flow f;
  if (!extract_string_field(body, "id", f.id))
    f.id = "flow1";

  // Accept nested {"trigger": {"method": ..., "path": ...}} or flat method/path.
  size_t trigger_key_pos = body.find("\"trigger\"");
  if (trigger_key_pos != std::string_view::npos)
  {
    size_t colon_pos = body.find(':', trigger_key_pos);
    size_t obj_start = 0;
    size_t obj_end = 0;

    if (colon_pos != std::string_view::npos && extract_balanced(body, colon_pos + 1, obj_start, obj_end))
    {
      std::string_view trigger_obj = body.substr(obj_start, obj_end - obj_start);
      extract_string_field(trigger_obj, "method", f.method);
      extract_string_field(trigger_obj, "path", f.path);
    }
  }

  if (f.method.empty())
    extract_string_field(body, "method", f.method);
  if (f.path.empty())
    extract_string_field(body, "path", f.path);
  if (f.method.empty())
    f.method = "GET";

  f.method = upper_method(f.method);

  if (f.path.empty())
    return std::nullopt;

  // Parse the ordered "blocks": [...] array (capped at 32 blocks per flow).
  size_t blocks_key_pos = body.find("\"blocks\"");
  if (blocks_key_pos != std::string_view::npos)
  {
    size_t colon_pos = body.find(':', blocks_key_pos);
    size_t arr_start = 0;
    size_t arr_end = 0;

    if (colon_pos != std::string_view::npos && extract_balanced(body, colon_pos + 1, arr_start, arr_end))
    {
      std::string_view blocks_arr = body.substr(arr_start, arr_end - arr_start);
      size_t pos = 0;

      while (pos < blocks_arr.size())
      {
        skip_ws(blocks_arr, pos);
        if (pos >= blocks_arr.size())
          break;

        if (blocks_arr[pos] == ',' || blocks_arr[pos] != '{')
        {
          ++pos;
          continue;
        }

        size_t obj_start = 0;
        size_t obj_end = 0;
        if (!extract_balanced(blocks_arr, pos, obj_start, obj_end))
          break;

        f.blocks.push_back(parse_block_object(blocks_arr.substr(obj_start, obj_end - obj_start)));
        pos = obj_end;

        if (f.blocks.size() > 32)
          break;
      }
    }
  }

  if (f.blocks.size() > 32)
    f.blocks.resize(32);

  return f;
}

std::vector<Flow> FlowStore::parse_many(std::string_view body) noexcept
{
  std::vector<Flow> out;
  if (body.empty())
    return out;

  size_t i = 0;
  skip_ws(body, i);

  // Top-level JSON array of flows (capped at 128 flows).
  if (i < body.size() && body[i] == '[')
  {
    ++i;

    while (i < body.size() && out.size() < 128)
    {
      skip_ws(body, i);
      if (i >= body.size() || body[i] == ']')
        break;

      if (body[i] == ',' || body[i] != '{')
      {
        ++i;
        continue;
      }

      size_t obj_start = 0;
      size_t obj_end = 0;
      if (!extract_balanced(body, i, obj_start, obj_end))
        break;

      if (auto flow = parse_json(body.substr(obj_start, obj_end - obj_start)))
        out.push_back(std::move(*flow));

      i = obj_end;
    }

    return out;
  }

  // Fallback: single flow object.
  if (auto f = parse_json(body))
    out.push_back(std::move(*f));

  return out;
}

// ---------------------------------------------------------------------------
// FlowExecutor
// ---------------------------------------------------------------------------

// Expands {{...}} placeholders inside flow strings using request data and block vars.
std::string FlowExecutor::render_template(std::string_view tmpl, const http::Request &req,
                                          const std::unordered_map<std::string, std::string> &params,
                                          const std::unordered_map<std::string, std::string> &vars) noexcept
{
  std::string out;
  out.reserve(tmpl.size() + 16);

  size_t i = 0;
  while (i < tmpl.size())
  {
    size_t open = tmpl.find("{{", i);
    if (open == std::string_view::npos)
    {
      out.append(tmpl.substr(i));
      break;
    }

    out.append(tmpl.substr(i, open - i));

    size_t close = tmpl.find("}}", open + 2);
    if (close == std::string_view::npos)
    {
      out.append(tmpl.substr(open));
      break;
    }

    // Trim spaces inside the braces so "{{ params.id }}" works too.
    std::string_view expr = tmpl.substr(open + 2, close - (open + 2));
    while (!expr.empty() && (expr.front() == ' ' || expr.front() == '\t'))
      expr.remove_prefix(1);
    while (!expr.empty() && (expr.back() == ' ' || expr.back() == '\t'))
      expr.remove_suffix(1);

    std::string val;

    if (expr == "method")
    {
      val = req.method;
    }
    else if (expr == "path")
    {
      val = req.path;
    }
    else if (expr == "body")
    {
      val = req.body;
    }
    else if (expr.starts_with("params."))
    {
      auto it = params.find(std::string(expr.substr(7)));
      val = (it != params.end()) ? it->second : req.param(expr.substr(7));
    }
    else if (expr.starts_with("query."))
    {
      val = req.query_param(expr.substr(6));
    }
    else if (expr.starts_with("header."))
    {
      val = req.header_or(expr.substr(7));
    }
    else if (expr.starts_with("vars."))
    {
      auto it = vars.find(std::string(expr.substr(5)));
      val = (it != vars.end()) ? it->second : "";
    }
    else if (expr.starts_with("counter."))
    {
      auto it = vars.find(std::string(expr));
      val = (it != vars.end()) ? it->second : "0";
    }
    else
    {
      // Bare {{name}} checks vars (e.g. after kvGet as="myvar"); otherwise leave it untouched.
      auto it = vars.find(std::string(expr));
      val = (it != vars.end()) ? it->second : std::string(tmpl.substr(open, close + 2 - open));
    }

    out += val;
    i = close + 2;
  }

  return out;
}

void FlowExecutor::execute(const Flow &flow, const http::Request &req, http::Response &res,
                           const std::unordered_map<std::string, std::string> &params) noexcept
{
  // Shared scratchpad passed between blocks during a single request.
  std::unordered_map<std::string, std::string> vars;

  for (const auto &b : flow.blocks)
  {
    // --- Chain blocks (update vars or log, then continue) ---

    if (b.type == "log")
    {
      std::string msg = render_template(block_prop(b, "message", "[flow " + flow.id + "]"), req, params, vars);
      std::cout << msg << std::endl;
    }

    else if (b.type == "auth" || b.type == "requireToken")
    {
      std::string expected = render_template(block_prop(b, "token"), req, params, vars);
      std::string header_name = block_prop(b, "header", "X-Auth-Token");
      if (header_name.empty())
        header_name = "X-Auth-Token";

      // Check header first, then fall back to query param and cookie.
      std::string got = req.header_or(header_name);
      if (got.empty())
        got = req.query_param(header_name);
      if (got.empty())
        got = req.cookie(header_name);

      if (expected.empty() || got != expected)
      {
        res.status(401).json("{\"ok\":false,\"error\":\"unauthorized\"}").send();
        return;
      }
    }

    else if (b.type == "counter")
    {
      std::string name = render_template(block_prop(b, "name", "visits"), req, params, vars);
      if (name.empty())
        name = "visits";

      long long step = safe_stoi(render_template(block_prop(b, "step", "1"), req, params, vars), 1);
      if (step == 0)
        step = 1;
      if (step < -1000000)
        step = -1000000;
      if (step > 1000000)
        step = 1000000;

      long long next = KvStore::instance().incr(name, step);
      vars["counter." + name] = std::to_string(next);
      vars[name] = std::to_string(next);
    }

    else if (b.type == "kvSet" || b.type == "kvset" || b.type == "set")
    {
      std::string k = render_template(block_prop(b, "key"), req, params, vars);
      std::string v = render_template(block_prop(b, "value"), req, params, vars);

      if (!k.empty())
      {
        KvStore::instance().set(k, v);
        vars[k] = v;
      }
    }

    else if (b.type == "kvGet" || b.type == "kvget" || b.type == "get")
    {
      std::string k = render_template(block_prop(b, "key"), req, params, vars);
      std::string as = block_prop(b, "as", k);
      if (as.empty())
        as = k;

      std::string def = render_template(block_prop(b, "default"), req, params, vars);
      vars[as] = KvStore::instance().get(k, def);
    }

    else if (b.type == "delay")
    {
      long long ms = safe_stoi(render_template(block_prop(b, "ms", "500"), req, params, vars), 500);
      if (ms < 0)
        ms = 0;
      if (ms > 10000)
        ms = 10000; // cap at 10s so a demo flow can't tie up a worker forever

      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }

    else if (b.type == "time")
    {
      std::string as = block_prop(b, "as", "now");
      if (as.empty())
        as = "now";

      auto now = std::chrono::system_clock::now();
      long long epoch = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
      std::time_t t = std::chrono::system_clock::to_time_t(now);
      char buf[32] = "";

      // Format as UTC ISO-8601 using thread-safe gmtime variants.
      std::tm gm_buf{};
#ifdef NOMOS_IS_WINDOWS
      bool ok = (gmtime_s(&gm_buf, &t) == 0);
#else
      bool ok = (gmtime_r(&t, &gm_buf) != nullptr);
#endif
      if (ok)
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gm_buf);

      vars[as] = std::to_string(epoch);
      vars[as + ".iso"] = buf;
      vars["now"] = std::to_string(epoch);
    }

    else if (b.type == "random")
    {
      long long lo = safe_stoi(render_template(block_prop(b, "min", "1"), req, params, vars), 1);
      long long hi = safe_stoi(render_template(block_prop(b, "max", "100"), req, params, vars), 100);

      if (lo > hi)
        std::swap(lo, hi);
      if (hi - lo > 1000000)
        hi = lo + 1000000;

      std::string as = block_prop(b, "as", "rand");
      if (as.empty())
        as = "rand";

      static std::mutex rng_mutex;
      static std::mt19937 rng{std::random_device{}()};
      long long v = lo;

      {
        std::lock_guard lock(rng_mutex);
        std::uniform_int_distribution<long long> dist(lo, hi);
        v = dist(rng);
      }

      vars[as] = std::to_string(v);
    }

    else if (b.type == "requireQuery" || b.type == "requirequery")
    {
      std::string k = render_template(block_prop(b, "key"), req, params, vars);
      std::string expected = render_template(block_prop(b, "expected", block_prop(b, "value")), req, params, vars);
      std::string got = req.query_param(k);

      if (k.empty() || got.empty() || (!expected.empty() && got != expected))
      {
        res.status(400).json("{\"ok\":false,\"error\":\"missing query: " + json_escape(k) + "\"}").send();
        return;
      }

      vars[k] = got;
    }

    else if (b.type == "requireHeader" || b.type == "requireheader")
    {
      std::string k = render_template(block_prop(b, "key", block_prop(b, "header")), req, params, vars);
      std::string expected = render_template(block_prop(b, "expected", block_prop(b, "value")), req, params, vars);
      std::string got = req.header_or(k);

      if (k.empty() || got.empty() || (!expected.empty() && got != expected))
      {
        res.status(400).json("{\"ok\":false,\"error\":\"missing header: " + json_escape(k) + "\"}").send();
        return;
      }

      vars[k] = got;
    }

    // --- Terminal blocks (send a response and stop the flow) ---

    else if (b.type == "redirect")
    {
      std::string url = render_template(block_prop(b, "url", block_prop(b, "path", "/")), req, params, vars);
      int status = safe_stoi(render_template(block_prop(b, "status", "302"), req, params, vars), 302);

      if (url.empty())
        url = "/";
      if (status != 301 && status != 302)
        status = 302;

      res.redirect(url, static_cast<unsigned short>(status));
      return;
    }

    else if (b.type == "echo")
    {
      auto append_map = [](std::string &out, const std::unordered_map<std::string, std::string> &m)
      {
        bool first = true;
        for (const auto &kv : m)
        {
          if (!first)
            out += ",";
          first = false;
          out += "\"" + json_escape(kv.first) + "\":\"" + json_escape(kv.second) + "\"";
        }
      };

      std::string j = "{\"method\":\"" + json_escape(req.method) + "\",\"path\":\"" + json_escape(req.path) + "\"";
      j += ",\"params\":{";
      append_map(j, params);
      j += "},\"query\":{";
      append_map(j, req.query);
      j += "},\"vars\":{";
      append_map(j, vars);
      j += "}}";

      res.json(j).send();
      return;
    }

    else if (b.type == "respond")
    {
      int status = 200;
      if (auto it = b.props.find("status"); it != b.props.end())
        status = safe_stoi(it->second, 200);

      std::string body;
      if (auto it = b.props.find("body"); it != b.props.end())
        body = render_template(it->second, req, params, vars);

      res.status(static_cast<unsigned short>(status)).body(std::move(body)).send();
      return;
    }

    else if (b.type == "json")
    {
      std::string j = "{}";
      if (auto it = b.props.find("json"); it != b.props.end())
        j = render_template(it->second, req, params, vars);
      else if (auto it = b.props.find("body"); it != b.props.end())
        j = render_template(it->second, req, params, vars);

      res.json(j).send();
      return;
    }

    else if (b.type == "file")
    {
      std::string p;
      if (auto it = b.props.find("path"); it != b.props.end())
        p = render_template(it->second, req, params, vars);
      if (p.empty())
        p = "public/index.html";

      // Block absolute paths and ".." traversal from untrusted flow inputs.
      std::filesystem::path fs_path{p};
      bool traversal = fs_path.is_absolute();
      for (const auto &part : fs_path)
      {
        if (part == "..")
        {
          traversal = true;
          break;
        }
      }

      if (traversal)
      {
        res.status(403).json("{\"ok\":false,\"error\":\"forbidden\"}").send();
        return;
      }

      res.file(p).send();
      return;
    }
  }

  // No terminal block ran: send a minimal reply so the client doesn't hang.
  res.status(200).body("ok").send();
}

} // namespace nomos::flow
