// SPDX-License-Identifier: AGPL-3.0-or-later
// Test doubles of the core's system interfaces. Nothing in here starts a process or reads the real
// environment: a command that the test did not script fails loudly (FileNotFoundError), exactly like a
// missing program.
#pragma once

#include <filesystem>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/services.hh"

namespace aict {

namespace fs = std::filesystem;

class FakeHost : public aic::Host {
 public:
  aic::Env env;
  std::set<std::string> tools;  // names `which` finds, as /fake/bin/<name>
  unsigned euid_value = 1000;
  std::uint64_t free_value = 50ULL << 30;
  aic::Timestamp clock;
  bool block_device = false;
  fs::path cwd_value;

  FakeHost() { clock.year = 2026; clock.month = 12; clock.day = 26; clock.hour = 12; clock.minute = 34; clock.second = 56; }

  aic::Env environ() const override { return env; }
  std::optional<std::string> which(const std::string& name, const std::optional<std::string>&) const override {
    if (name.find('/') != std::string::npos) return std::nullopt;
    if (tools.count(name)) return "/fake/bin/" + name;
    return std::nullopt;
  }
  unsigned euid() const override { return euid_value; }
  std::uint64_t free_bytes(const fs::path&) const override { return free_value; }
  fs::path cwd() const override { return cwd_value.empty() ? fs::current_path() : cwd_value; }
  aic::Timestamp now() const override { return clock; }
  bool is_block_device(const fs::path& path) const override {
    py_stat(path);
    return block_device;
  }

 private:
  static void py_stat(const fs::path& p) {
    std::error_code ec;
    if (!fs::exists(p, ec)) throw aic::os_error(2, p.string());
  }
};

class FakeRunner : public aic::CommandRunner {
 public:
  using RunFn = std::function<aic::CommandResult(const std::vector<std::string>&, const aic::CommandOptions&)>;
  using StreamFn = std::function<int(const std::vector<std::string>&, const aic::Env*,
                                     const std::function<void(std::string_view)>&)>;
  std::vector<std::vector<std::string>> calls;
  RunFn on_run;
  StreamFn on_stream;

  aic::CommandResult run(const std::vector<std::string>& argv, const aic::CommandOptions& options) override {
    calls.push_back(argv);
    if (!on_run) throw aic::os_error(2, argv.empty() ? "" : argv[0]);
    return on_run(argv, options);
  }
  int stream(const std::vector<std::string>& argv, const aic::Env* env,
             const std::function<void(std::string_view)>& on_chunk) override {
    calls.push_back(argv);
    if (!on_stream) throw aic::os_error(2, argv.empty() ? "" : argv[0]);
    return on_stream(argv, env, on_chunk);
  }
};

// Everything a test needs, wired together.
struct Sandbox {
  FakeHost host;
  FakeRunner runner;
  std::ostringstream out, err;
  std::istringstream in;
  aic::Services sv{runner, host, out, err, in};
};

}  // namespace aict
