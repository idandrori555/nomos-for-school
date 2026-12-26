#include "flow.hpp"
#include "nomos.hpp"
#include "types.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
std::string escape_json_str(std::string_view s)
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

// Serves examples/public/* regardless of CWD (examples/, repo root, or build/).
bool serve_public(nomos::http::Response &res, const std::string &filename)
{
  std::string paths[] = {
      "public/" + filename,                // CWD=examples/
      "examples/public/" + filename,       // CWD=repo root
      "../examples/public/" + filename,    // CWD=build/
      "../../examples/public/" + filename, // CWD=build subdir
  };
  for (const auto &p : paths)
  {
    std::error_code ec;
    auto canonical = std::filesystem::canonical(p, ec);
    if (!ec && std::filesystem::is_regular_file(canonical, ec))
    {
      res.file(canonical.string()).send();
      return true;
    }
  }
  res.status(404).body("Builder asset missing: " + filename).send();
  return false;
}
} // namespace

int main()
{
  using namespace nomos;
  using namespace nomos::http;

  static flow::FlowStore g_flows;
  g_flows.load_default();

  App app;

  // Simple logging middleware
  // app.use([](const Request &req, auto &, auto next)
  //         {
  //           std::cout << "[" << req.method << "] " << req.path << std::endl;
  //           next();
  //         });

  // app.use([](const auto &, auto &, auto next)
  //         {
  //           std::cout << "Second Middleware" << std::endl;
  //           next();
  //         });

  app.get("/", [](const auto &, Response &res)
          {
            res.status(200)
                .body("Hello from C++23! Open <a href='/builder'>/builder</a> for the visual backend builder.")
                .send();
          });

  // Serve static assets natively
  app.get("/html", [](const auto &, Response &res)
          {
            if (!serve_public(res, "index.html"))
              return;
          });

  // ---- Visual builder GUI ----
  app.get("/builder", [](const auto &, Response &res)
          {
            serve_public(res, "builder.html");
          });
  app.get("/builder.js", [](const auto &, Response &res)
          {
            serve_public(res, "builder.js");
          });
  app.get("/builder.css", [](const auto &, Response &res)
          {
            serve_public(res, "builder.css");
          });

  // ---- Flow API (the GUI's protocol) ----
  app.get("/api/flows", [](const auto &, Response &res)
          {
            res.json(g_flows.to_json()).send();
          });

  app.post("/api/flows", [](const Request &req, Response &res)
           {
             auto flow = flow::FlowStore::parse_json(req.body);
             if (!flow.has_value())
             {
               res.status(400).json("{\"ok\":false,\"error\":\"bad flow json\"}").send();
               return;
             }
             std::string id = flow->id;
             g_flows.save(std::move(*flow));
             g_flows.save_default();
             res.json("{\"ok\":true,\"id\":\"" + escape_json_str(id) + "\"}").send();
           });

  // Dynamic flows run here when no static route matched.
  // Same Request/Response as hand-written handlers — GUI blocks "compile" to this.
  app.setFallback([](const Request &req, Response &res, auto)
                  {
                    std::unordered_map<std::string, std::string> params;
                    auto flow = g_flows.find_match(req.method, req.path, params);
                    if (!flow.has_value())
                    {
                      res.status(404).send("Not Found! Try /builder to create this route visually.");
                      return;
                    }
                    flow::FlowExecutor::execute(*flow, req, res, params);
                  });

  // Start listening on port 1234 (HTTPS if both NOMOS_TLS_CERT and NOMOS_TLS_KEY are set)
  const char *tls_cert = std::getenv("NOMOS_TLS_CERT");
  const char *tls_key = std::getenv("NOMOS_TLS_KEY");
  const bool use_https = tls_cert != nullptr && tls_cert[0] != '\0' && tls_key != nullptr && tls_key[0] != '\0';

  if (use_https)
  {
    app.listen_https(1234, tls_cert, tls_key, [](auto port)
                     {
                       std::cout << "Nomos server online at https://localhost:" << port << std::endl;
                       std::cout << "Visual builder at https://localhost:" << port << "/builder" << std::endl;
                     });
  }
  else
  {
    if ((tls_cert && tls_cert[0] != '\0') || (tls_key && tls_key[0] != '\0'))
      std::cerr << "Both NOMOS_TLS_CERT and NOMOS_TLS_KEY must be set for HTTPS; falling back to HTTP." << std::endl;

    app.listen(1234, [](auto port)
               {
                 std::cout << "Nomos server online at http://localhost:" << port << std::endl;
                 std::cout << "Visual builder at http://localhost:" << port << "/builder" << std::endl;
               });
  }

  return 0;
}
