#include "flow.hpp"
#include "http.hpp"
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

namespace nomos::flow
{
namespace
{

void skip_ws(std::string_view s, size_t &i) noexcept
{
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
    ++i;
}

// Parses "quoted" starting at s[i]=='"'. Handles \" \\ \n \r \t. Returns false on EOF.
bool parse_quoted(std::string_view s, size_t &i, std::string &out) noexcept
{
  out.clear();
  if (i >= s.size() || s[i] != '"')
    return false;
  ++i;
  while (i < s.size())
  {
    char c = s[i];
    if (c == '"')
    {
      ++i;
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

// Finds "key" : "stringValue" anywhere after pos. Returns false if missing.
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
  {
    return parse_quoted(s, i, out);
  }
  // Bare token (number / true / false): read until , } ]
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

// Returns the {...} or [...] range starting at first '{'/'[' at/after pos.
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
    i = 1;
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

std::string upper_method(std::string_view m)
{
  std::string out(m);
  for (char &c : out)
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - ('a' - 'A'));
  return out;
}

// ---- Tiny persistent key/value store (data/kv.json) for counter/kv blocks ----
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
    if (key.empty() || key.size() > 128 || value.size() > 8192)
      return;
    ensure_loaded();
    {
      std::lock_guard lock(m_mutex);
      m_map[key] = value;
    }
    persist();
  }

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
        (void)cur;
        next = cur + step;
        if (next < -999999999 || next > 999999999)
          next = cur; // clamp, don't overflow the demo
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
      // Parse flat {"k":"v",...} pairs.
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

} // namespace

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

  size_t pi = 0, qi = 0;
  while (true)
  {
    bool p_end = (pi >= pattern.size());
    bool q_end = (qi >= path.size());
    if (p_end && q_end)
      return true;
    if (p_end != q_end)
      return false;
    auto [p_seg, p_next] = next_segment(pattern, pi);
    auto [q_seg, q_next] = next_segment(path, qi);
    if (p_seg.data() == nullptr || q_seg.data() == nullptr)
      return false;
    if (!p_seg.empty() && p_seg.front() == ':')
    {
      if (q_seg.empty() || p_seg.size() < 2)
        return false;
      out_params.emplace(std::string(p_seg.substr(1)), http::HttpParser::url_decode(q_seg));
    }
    else if (p_seg != q_seg)
      return false;
    if (p_next == std::string_view::npos && q_next == std::string_view::npos)
      return true;
    if ((p_next == std::string_view::npos) != (q_next == std::string_view::npos))
      return false;
    pi = p_next;
    qi = q_next;
  }
}

std::optional<Flow> FlowStore::find_match(std::string_view method, std::string_view path,
                                          std::unordered_map<std::string, std::string> &out_params) const noexcept
{
  out_params.clear();
  std::string m = upper_method(method);
  std::lock_guard lock(m_mutex);
  // Exact match first.
  for (const auto &f : m_flows)
  {
    if ((f.method == m || f.method == "ALL") && f.path == path)
      return f;
  }
  // Param patterns.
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
    out += "{\"id\":\"" + json_escape(f.id) + "\",\"trigger\":{\"method\":\"" + json_escape(f.method) + "\",\"path\":\"" +
           json_escape(f.path) + "\"},\"blocks\":[";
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
  // Empty file or "[]" -> clear is fine; garbage -> keep old flows.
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
  // Prefer repo data dir, fall back to CWD.
  if (save_to_file("data/flows.json"))
    return true;
  if (save_to_file("../data/flows.json"))
    return true;
  return save_to_file("flows.json");
}

namespace
{
FlowBlock parse_block_object(std::string_view obj) noexcept
{
  FlowBlock b;
  std::string t;
  if (extract_string_field(obj, "type", t))
    b.type = t;
  // Known string props (all stored as strings; status/step/ms stay strings until execute).
  const char *keys[] = {"message", "status", "body", "json", "path", "contentType", "file",
                        "text", "as", "token", "header", "name", "step", "key",
                        "value", "default", "url", "ms", "min", "max", "expected",
                        "format"};
  for (auto k : keys)
  {
    std::string v;
    if (extract_string_field(obj, k, v))
      b.props[k] = v;
  }
  if (b.type.empty())
    b.type = "log";
  // Alias "file" prop -> "path" for file blocks.
  if (b.type == "file" && !b.props.count("path") && b.props.count("file"))
    b.props["path"] = b.props["file"];
  return b;
}
} // namespace

std::optional<Flow> FlowStore::parse_json(std::string_view body) noexcept
{
  if (body.empty() || body.find('{') == std::string_view::npos)
    return std::nullopt;
  Flow f;
  if (!extract_string_field(body, "id", f.id))
    f.id = "flow1";

  // trigger.{method,path} if present, else flat method/path.
  size_t trig_pos = body.find("\"trigger\"");
  if (trig_pos != std::string_view::npos)
  {
    size_t colon = body.find(':', trig_pos);
    size_t os = 0, oe = 0;
    if (colon != std::string_view::npos && extract_balanced(body, colon + 1, os, oe))
    {
      std::string_view trig = body.substr(os, oe - os);
      extract_string_field(trig, "method", f.method);
      extract_string_field(trig, "path", f.path);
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

  // blocks: [...]
  size_t bpos = body.find("\"blocks\"");
  if (bpos != std::string_view::npos)
  {
    size_t colon = body.find(':', bpos);
    size_t as = 0, ae = 0;
    if (colon != std::string_view::npos && extract_balanced(body, colon + 1, as, ae))
    {
      std::string_view arr = body.substr(as, ae - as);
      size_t i = 0;
      while (i < arr.size())
      {
        skip_ws(arr, i);
        if (i >= arr.size())
          break;
        if (arr[i] == ',')
        {
          ++i;
          continue;
        }
        if (arr[i] != '{')
        {
          ++i;
          continue;
        }
        size_t os = 0, oe = 0;
        if (!extract_balanced(arr, i, os, oe))
          break;
        f.blocks.push_back(parse_block_object(arr.substr(os, oe - os)));
        i = oe;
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
  if (i < body.size() && body[i] == '[')
  {
    // Array of flows.
    ++i;
    while (i < body.size() && out.size() < 128)
    {
      skip_ws(body, i);
      if (i >= body.size())
        break;
      if (body[i] == ']')
        break;
      if (body[i] == ',')
      {
        ++i;
        continue;
      }
      if (body[i] != '{')
      {
        ++i;
        continue;
      }
      size_t os = 0, oe = 0;
      if (!extract_balanced(body, i, os, oe))
        break;
      if (auto f = parse_json(body.substr(os, oe - os)))
        out.push_back(std::move(*f));
      i = oe;
    }
    return out;
  }
  if (auto f = parse_json(body))
    out.push_back(std::move(*f));
  return out;
}

std::string FlowExecutor::sha256_hex(std::string_view input) noexcept
{
  // Compact FIPS-180 SHA-256, no deps. Small inputs only (flow text fields).
  static constexpr unsigned K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  auto rotr = [](unsigned x, unsigned n) noexcept
  {
    return (x >> n) | (x << (32 - n));
  };

  std::string msg(input);
  unsigned long long bit_len = static_cast<unsigned long long>(msg.size()) * 8ULL;
  msg.push_back(static_cast<char>(0x80));
  while (msg.size() % 64 != 56)
    msg.push_back(0);
  for (int i = 7; i >= 0; --i)
    msg.push_back(static_cast<char>((bit_len >> (i * 8)) & 0xFF));

  unsigned h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

  const size_t nblocks = msg.size() / 64;
  for (size_t bi = 0; bi < nblocks; ++bi)
  {
    const auto *p = reinterpret_cast<const unsigned char *>(msg.data() + bi * 64);
    unsigned w[64];
    for (int i = 0; i < 16; ++i)
      w[i] = (static_cast<unsigned>(p[i * 4]) << 24) | (static_cast<unsigned>(p[i * 4 + 1]) << 16) |
             (static_cast<unsigned>(p[i * 4 + 2]) << 8) | static_cast<unsigned>(p[i * 4 + 3]);
    for (int i = 16; i < 64; ++i)
    {
      unsigned s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      unsigned s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    unsigned a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i)
    {
      unsigned S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      unsigned ch = (e & f) ^ (~e & g);
      unsigned t1 = hh + S1 + ch + K[i] + w[i];
      unsigned S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      unsigned maj = (a & b) ^ (a & c) ^ (b & c);
      unsigned t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  static constexpr char HEX[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (unsigned v : h)
    for (int i = 7; i >= 0; --i)
    {
      out.push_back(HEX[(v >> (i * 4 + 4)) & 0xF]);
      out.push_back(HEX[(v >> (i * 4)) & 0xF]);
    }
  return out;
}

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
    std::string_view expr = tmpl.substr(open + 2, close - (open + 2));
    while (!expr.empty() && (expr.front() == ' ' || expr.front() == '\t'))
      expr.remove_prefix(1);
    while (!expr.empty() && (expr.back() == ' ' || expr.back() == '\t'))
      expr.remove_suffix(1);

    std::string val;
    if (expr == "method")
      val = req.method;
    else if (expr == "path")
      val = req.path;
    else if (expr == "body")
      val = req.body;
    else if (expr.starts_with("params."))
    {
      auto it = params.find(std::string(expr.substr(7)));
      if (it != params.end())
        val = it->second;
      else
        val = req.param(expr.substr(7));
    }
    else if (expr.starts_with("query."))
      val = req.query_param(expr.substr(6));
    else if (expr.starts_with("header."))
      val = req.header_or(expr.substr(7));
    else if (expr.starts_with("vars."))
    {
      auto it = vars.find(std::string(expr.substr(5)));
      if (it != vars.end())
        val = it->second;
      else
        val = "";
    }
    else if (expr == "hash")
    {
      auto it = vars.find("hash");
      val = (it != vars.end()) ? it->second : "";
    }
    else if (expr.starts_with("counter."))
    {
      auto it = vars.find(std::string(expr));
      val = (it != vars.end()) ? it->second : "0";
    }
    else
    {
      // Bare {{name}} falls back to vars (so {{myvar}} works after kvGet/hash as="myvar").
      auto it = vars.find(std::string(expr));
      val = (it != vars.end()) ? it->second : std::string(tmpl.substr(open, close + 2 - open));
    }
    out += val;
    i = close + 2;
  }
  return out;
}

namespace
{
std::string block_prop(const FlowBlock &b, std::string_view key, std::string_view fallback = "") noexcept
{
  auto it = b.props.find(std::string(key));
  return it != b.props.end() ? it->second : std::string(fallback);
}
} // namespace

void FlowExecutor::execute(const Flow &flow, const http::Request &req, http::Response &res,
                           const std::unordered_map<std::string, std::string> &params) noexcept
{
  std::unordered_map<std::string, std::string> vars; // written by hash/counter/kv, read via {{vars.x}}
  for (const auto &b : flow.blocks)
  {
    if (b.type == "log")
    {
      std::string msg = render_template(block_prop(b, "message", "[flow " + flow.id + "]"), req, params, vars);
      std::cout << msg << std::endl;
    }
    else if (b.type == "hash")
    {
      std::string input = render_template(block_prop(b, "text"), req, params, vars);
      std::string as = block_prop(b, "as", "hash");
      if (as.empty())
        as = "hash";
      std::string hex = sha256_hex(input);
      vars[as] = hex;
      vars["hash"] = hex;
    }
    else if (b.type == "auth" || b.type == "requireToken")
    {
      std::string expected = render_template(block_prop(b, "token"), req, params, vars);
      std::string header_name = block_prop(b, "header", "X-Auth-Token");
      if (header_name.empty())
        header_name = "X-Auth-Token";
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
        ms = 10000; // never block a worker more than 10s in the demo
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
      // UTC, thread-safe-ish for the demo (single seconds resolution is fine).
      if (std::tm *gm = std::gmtime(&t))
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", gm);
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
        res.status(400).json("{\"ok\":false,\"error\":\"missing query: " + k + "\"}").send();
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
        res.status(400).json("{\"ok\":false,\"error\":\"missing header: " + k + "\"}").send();
        return;
      }
      vars[k] = got;
    }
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
      auto esc = [](std::string_view s)
      {
        std::string o;
        for (char c : s)
        {
          if (c == '"')
            o += "\\\"";
          else if (c == '\\')
            o += "\\\\";
          else if (c == '\n')
            o += "\\n";
          else if (c == '\r')
            o += "\\r";
          else if (c == '\t')
            o += "\\t";
          else
            o.push_back(c);
        }
        return o;
      };
      std::string j = "{\"method\":\"" + esc(req.method) + "\",\"path\":\"" + esc(req.path) + "\"";
      j += ",\"params\":{";
      bool first = true;
      for (const auto &kv : params)
      {
        if (!first)
          j += ",";
        first = false;
        j += "\"" + esc(kv.first) + "\":\"" + esc(kv.second) + "\"";
      }
      j += "},\"query\":{";
      first = true;
      for (const auto &kv : req.query)
      {
        if (!first)
          j += ",";
        first = false;
        j += "\"" + esc(kv.first) + "\":\"" + esc(kv.second) + "\"";
      }
      j += "},\"vars\":{";
      first = true;
      for (const auto &kv : vars)
      {
        if (!first)
          j += ",";
        first = false;
        j += "\"" + esc(kv.first) + "\":\"" + esc(kv.second) + "\"";
      }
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
      res.file(p).send();
      return;
    }
  }
  // No terminal block: send a tiny default so the connection doesn't hang.
  res.status(200).body("ok").send();
}

} // namespace nomos::flow
