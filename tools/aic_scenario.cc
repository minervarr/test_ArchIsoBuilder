// SPDX-License-Identifier: AGPL-3.0-or-later
// aic_scenario SPEC.json: runs ONE conformance scenario on the C++ core against scripted fakes and prints a
// canonical transcript (stdout, stderr, commands that would have run, returned data). The Python harness
// (conformance/conformance.py) runs the same scenario on the Python reference and compares the transcripts.
// It never starts a process: every external program is answered by the script below.
#include <sys/stat.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#include "archiso_creation/archiso_creation.hh"
#include "../tests/fakes.hh"

using namespace aic;
using json::Value;

namespace {

struct Spec {
  Value v;
  const Value* find(const std::string& k) const { return v.find(k); }
  bool has(const std::string& k) const { const Value* x = find(k); return x && !x->is_null(); }
  std::string str(const std::string& k, const std::string& def = "") const {
    const Value* x = find(k);
    return x && x->is_string() ? x->text() : def;
  }
  long long num(const std::string& k, long long def) const {
    const Value* x = find(k);
    return x && x->type() == Value::Type::Int ? x->as_int() : def;
  }
  bool flag(const std::string& k, bool def = false) const {
    const Value* x = find(k);
    return x && x->type() == Value::Type::Bool ? x->as_bool() : def;
  }
};

Value strings(const std::vector<std::string>& items) { return Value::array_of(items); }

std::string basename_of(const std::string& p) {
  auto pos = p.rfind('/');
  return pos == std::string::npos ? p : p.substr(pos + 1);
}

// The scripted world. Mirrors, rule by rule, the fakes of conformance.py.
class ScriptedRunner : public CommandRunner {
 public:
  explicit ScriptedRunner(const Spec& s) : spec(s) {}
  const Spec& spec;
  Value commands = Value::array();

  void record(const std::vector<std::string>& argv, const Env* env, bool capture) {
    Value rec = Value::object();
    rec.set("argv", strings(argv));
    if (env) {
      Value e = Value::object();
      for (const char* k : {"PATH", "LD_LIBRARY_PATH", "LC_ALL"}) {
        auto it = env->find(k);
        e.set(k, it == env->end() ? Value::null() : Value::string(it->second));
      }
      rec.set("env", std::move(e));
    } else {
      rec.set("env", Value::null());
    }
    rec.set("capture", Value::boolean(capture));
    commands.push(std::move(rec));
  }

  CommandResult run(const std::vector<std::string>& argv, const CommandOptions& opt) override {
    record(argv, opt.env, opt.capture);
    const std::string name = basename_of(argv[0]);
    CommandResult r;
    if (name == "cc") {
      std::string mode = spec.str("cc", "missing");
      if (mode == "missing") throw os_error(2, argv[0]);
      if (mode == "fail") { r.returncode = 1; return r; }
      std::string dst = argv[5], src = argv[6];
      py::write_bytes(dst, "CC-OUTPUT\n" + py::read_bytes(src));
      return r;
    }
    if (name == "git" && argv[0] == "git") {
      std::string mode = spec.str("git", "none");
      if (mode == "none") throw os_error(2, argv[0]);
      if (mode == "fail") { r.returncode = 128; return r; }
      const std::string& a = argv[3];
      if (a == "rev-parse" && argv[4] == "HEAD") r.out = "0123abcdef\n";
      else if (a == "rev-parse" && argv[4] == "--abbrev-ref") r.out = "main\n";
      else if (a == "status") r.out = mode == "clean" ? "" : " M sway/base.conf\n?? streamer/\n\n";
      else if (a == "rev-parse" && argv[4] == "--show-toplevel") r.out = "/fake/top\n";
      return r;
    }
    if (name == "bash" && argv.size() == 3 && argv[1] == "-n") {
      std::string text;
      try { text = py::read_bytes(argv[2]); } catch (const Error&) { r.returncode = 1; r.err = "cannot read\n"; return r; }
      if (text.find("SYNTAXERR") != std::string::npos) { r.returncode = 2; r.err = argv[2] + ": line 1: syntax error\n"; }
      return r;
    }
    if (name == "sway" && argv.size() == 4) {
      std::string text = py::read_bytes(argv[3]);
      if (text.find("SWAYERR") != std::string::npos) { r.returncode = 1; r.err = "bad config\n"; r.out = "ignored\n"; }
      return r;
    }
    if (name == "unshare") { r.returncode = static_cast<int>(spec.num("unshare_rc", 0)); return r; }
    if (argv.size() == 2 && argv[1] == "--version") {
      if (name == "mkarchiso") { r.out = "mkarchiso 99.1\nsecond line\n"; return r; }
      if (name == "xorriso") { r.err = "xorriso 1.5.6 : RockRidge filesystem manipulator\nmore\n"; return r; }
      if (name == "mksquashfs") { r.out = "mksquashfs version 4.6.1 (2023/03/25)\n"; return r; }
    }
    if (name == "xorriso" && argv.size() == 8 && argv[1] == "-osirrox") {
      r.returncode = static_cast<int>(spec.num("xorriso_rc", 0));
      if (r.returncode) { r.err = " xorriso failed \n"; return r; }
      fs::path from = fs::path(spec.str("iso_tree")) / argv[6].substr(1);
      std::error_code ec;
      if (fs::is_directory(from, ec)) copy_tree(from, argv[7]);
      else if (fs::exists(from, ec)) copy2(from, argv[7]);
      return r;
    }
    if (name == "unsquashfs" && argv.size() == 5 && argv[1] == "-no-xattrs") {
      r.returncode = static_cast<int>(spec.num("unsquashfs_rc", 0));
      if (r.returncode) { r.err = "unsquashfs failed\n"; return r; }
      copy_tree(spec.str("squash_tree"), argv[3]);
      return r;
    }
    if (name == "lsblk") {
      r.returncode = static_cast<int>(spec.num("lsblk_rc", 0));
      if (spec.has("lsblk")) r.out = py::read_bytes(spec.str("lsblk"));
      return r;
    }
    if (name == "dd" || name == "sudo") { r.returncode = static_cast<int>(spec.num("dd_rc", 0)); return r; }
    if (name == "sync") { r.returncode = static_cast<int>(spec.num("sync_rc", 0)); return r; }
    throw os_error(2, argv[0]);
  }

  int stream(const std::vector<std::string>& argv, const Env* env,
             const std::function<void(std::string_view)>& on_chunk) override {
    record(argv, env, true);
    if (basename_of(argv[0]) != "mkarchiso") throw os_error(2, argv[0]);
    if (spec.has("mk_iso")) {
      fs::path out = argv[5];
      fs::create_directories(out);
      py::write_bytes(out / spec.str("mk_iso"), "FAKE-ISO-BYTES\n");
    }
    std::string text = spec.str("mk_output");
    for (std::size_t i = 0; i < text.size(); i += 7) on_chunk(std::string_view(text).substr(i, 7));
    return static_cast<int>(spec.num("mkarchiso_rc", 0));
  }
};

Value profile_json(const Profile& p) {
  Value o = Value::object();
  o.set("name", Value::string(p.name));
  o.set("description", Value::string(p.description));
  o.set("iso_name", Value::string(p.iso_name));
  o.set("iso_label", Value::string(p.iso_label));
  o.set("iso_publisher", Value::string(p.iso_publisher));
  o.set("iso_application", Value::string(p.iso_application));
  o.set("iso_version", Value::string(p.iso_version));
  o.set("live_user", Value::string(p.live_user));
  o.set("hostname", Value::string(p.hostname));
  o.set("locale", Value::string(p.locale));
  o.set("timezone", Value::string(p.timezone));
  o.set("cow_spacesize", Value::string(p.cow_spacesize));
  o.set("boot_timeout", Value::integer(p.boot_timeout));
  o.set("packages", strings(p.packages));
  Value ms = Value::array();
  for (const auto& m : p.machines) {
    Value mo = Value::object();
    mo.set("name", Value::string(m.name));
    mo.set("title", Value::string(m.title));
    mo.set("dmi", strings(m.dmi));
    mo.set("sway_source", Value::string(m.sway_source));
    mo.set("packages", strings(m.packages));
    mo.set("kernel_params", strings(m.kernel_params));
    mo.set("boot_order", Value::integer(m.boot_order));
    mo.set("cmdline_param", Value::string(m.cmdline_param()));
    ms.push(std::move(mo));
  }
  o.set("machines", std::move(ms));
  o.set("source_dir", Value::string(pstr(p.source_dir)));
  o.set("repo_root", Value::string(pstr(p.repo_root)));
  o.set("profile_file", Value::string(pstr(p.profile_file)));
  o.set("badged_binary", p.badged_binary ? Value::string(pstr(*p.badged_binary)) : Value::null());
  Value mp = Value::object();
  for (const auto& kv : p.machine_packages) mp.set(kv.first, strings(kv.second));
  // the original dict keeps machine order, not alphabetical order
  Value mp_ordered = Value::object();
  for (const auto& m : p.machines) mp_ordered.set(m.name, strings(p.machine_packages.at(m.name)));
  o.set("machine_packages", std::move(mp_ordered));
  o.set("all_packages", strings(p.all_packages()));
  return o;
}

std::optional<std::string> opt_str(const Spec& s, const std::string& k) {
  if (!s.has(k)) return std::nullopt;
  return s.str(k);
}

std::string file_text(const std::string& path) { return py::read_bytes(path); }

Value run_op(const Spec& spec, Services& sv, ScriptedRunner&) {
  const std::string op = spec.str("op");
  Value res = Value::object();
  auto profile = [&]() {
    return load_profile(spec.str("profile"), opt_str(spec, "source"), sv.host);
  };
  if (op == "profile") return profile_json(profile());
  if (op == "list") {
    fs::path root = spec.str("root");
    Value a = Value::array();
    for (const auto& p : list_profiles(root)) a.push(Value::string(pstr(p)));
    res.set("profiles", std::move(a));
    res.set("machines", strings(available_machines(root)));
    return res;
  }
  if (op == "find_profile") return Value::string(pstr(find_profile(spec.str("root"), spec.str("name"))));
  if (op == "render") {
    Profile p = profile();
    fs::path share = spec.str("share");
    fs::create_directories(spec.str("build"));
    fs::path pd = render(sv, p, spec.str("build"), share, spec.str("assets"));
    res.set("profile_dir", Value::string(pstr(pd)));
    return res;
  }
  if (op == "validate") {
    Profile p = profile();
    ValidationResult v = validate_rendered(sv, p, spec.str("profile_dir"));
    res.set("notes", strings(v.notes));
    res.set("errors", strings(v.errors));
    return res;
  }
  if (op == "doctor") {
    Profile p = profile();
    DoctorResult d = doctor(sv, spec.str("root"), p, opt_str(spec, "toolchain"));
    res.set("ok", Value::boolean(d.ok));
    res.set("notes", strings(d.notes));
    return res;
  }
  if (op == "toolchain") {
    fs::path root = find_toolchain(sv.host, spec.str("root"), opt_str(spec, "toolchain"));
    Env env = toolchain_env(sv.host, root);
    res.set("root", Value::string(pstr(root)));
    Value e = Value::object();
    for (const auto& kv : env) e.set(kv.first, Value::string(kv.second));
    res.set("env", std::move(e));
    res.set("share", Value::string(pstr(toolchain_share(root))));
    Value v = Value::object();
    for (const auto& kv : toolchain_version(sv, env)) v.set(kv.first, Value::string(kv.second));
    res.set("versions", std::move(v));
    return res;
  }
  if (op == "build") {
    Profile p = profile();
    fs::path iso = build_iso(sv, p, spec.str("profile_dir"), spec.str("build"), spec.str("out"), spec.str("toolchain"));
    res.set("iso", Value::string(pstr(iso)));
    return res;
  }
  if (op == "free_space") {
    check_free_space(sv, spec.str("build"), spec.str("out"));
    return Value::string("enough");
  }
  if (op == "verify") {
    VerifyResult v = verify_iso(sv, spec.str("iso"), spec.str("dir"), opt_str(spec, "toolchain"),
                                spec.has("root") ? std::optional<fs::path>(spec.str("root")) : std::nullopt);
    res.set("notes", strings(v.notes));
    res.set("errors", strings(v.errors));
    res.set("dir", Value::string(pstr(v.verify_dir)));
    return res;
  }
  if (op == "usb_list") return Value::integer(print_usb_disks(sv));
  if (op == "burn") return Value::integer(burn(sv, spec.str("iso"), spec.str("device"), spec.flag("yes")));
  if (op == "json") {
    return json::parse(file_text(spec.str("file")));
  }
  if (op == "jsonc") {
    res.set("stripped", Value::string(json::strip_jsonc(file_text(spec.str("file")))));
    return res;
  }
  if (op == "toml") return toml::parse(file_text(spec.str("file")));
  if (op == "util") {
    Value h = Value::array();
    for (const auto& n : spec.find("sizes")->items()) h.push(Value::string(human_size(static_cast<std::uint64_t>(n.as_int()))));
    res.set("human", std::move(h));
    res.set("sha256", Value::string(sha256_file(spec.str("file"))));
    res.set("dedupe", strings(dedupe({"b", "a", "b", "c", "a"})));
    res.set("sway", spec.has("sway_file") ? Value::string(patch_sway_idle(py::read_text(spec.str("sway_file")))) : Value::null());
    return res;
  }
  throw value_error("unknown scenario op " + op);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: aic_scenario SPEC.json\n";
    return 2;
  }
  Spec spec;
  spec.v = json::parse(py::read_bytes(argv[1]));

  aict::FakeHost host;
  if (const Value* env = spec.find("env"))
    for (const auto& kv : env->members()) host.env[kv.first] = kv.second.text();
  if (const Value* tools = spec.find("tools"))
    for (const auto& t : tools->items()) host.tools.insert(t.text());
  host.euid_value = static_cast<unsigned>(spec.num("euid", 1000));
  host.free_value = static_cast<std::uint64_t>(spec.num("free_bytes", 50LL << 30));
  host.block_device = spec.flag("block");
  host.clock.utc_offset_seconds = static_cast<int>(spec.num("tz_offset", 0));

  ScriptedRunner runner(spec);
  std::ostringstream out, err;
  std::istringstream in(spec.str("stdin"));
  Services sv{runner, host, out, err, in};

  std::string result_text;
  try {
    Value result = run_op(spec, sv, runner);
    result_text = json::dumps(result, 2);
  } catch (const Error& e) {
    const std::string& c = e.python_class();
    if (c == "TOMLDecodeError" || c == "UnicodeDecodeError") result_text = "ERROR " + c;
    else result_text = "ERROR " + c + ": " + e.what();
  }
  std::cout << "== stdout\n" << out.str() << "== stderr\n" << err.str() << "== commands\n";
  for (const auto& c : runner.commands.items()) std::cout << json::dumps(c, -1) << '\n';
  std::cout << "== result\n" << result_text << '\n';
  return 0;
}
