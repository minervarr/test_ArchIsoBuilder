// SPDX-License-Identifier: AGPL-3.0-or-later
// Unit tests of the C++ core of ArchIsoBuilder (src_ArchIsoBuilder). Nothing touches the real system:
// every external program is a FakeRunner, every host query a FakeHost, every file lives under a
// temporary folder. No mkarchiso, pacman, sudo, qemu, mount or network.
#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>

#include "archiso_creation/archiso_creation.hh"
#include "check.hh"
#include "fakes.hh"

using namespace aic;
using aict::FakeHost;
using aict::Sandbox;

namespace {

std::string scratch(const std::string& name) {
  fs::path dir = fs::path(AIC_TEST_TMP) / ("unit_" + name);
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir.string();
}

void put(const fs::path& p, const std::string& text, unsigned mode = 0644) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
  ::chmod(p.c_str(), mode);
}

std::string slurp(const fs::path& p) { return py::read_bytes(p); }

unsigned mode_of(const fs::path& p) {
  struct stat st;
  ::stat(p.c_str(), &st);
  return st.st_mode & 07777;
}

// A repository root (profiles/, assets/) next to an ownAurRepos folder with a fake badged binary.
struct Repo {
  fs::path top, root, source, share;
  explicit Repo(const std::string& name) {
    top = scratch(name);
    root = top / "src_ArchIsoBuilder";
    fs::create_directories(root);
    fs::copy(fs::path(AIC_SRC_DIR) / "profiles", root / "profiles", fs::copy_options::recursive);
    fs::copy(fs::path(AIC_SRC_DIR) / "assets", root / "assets", fs::copy_options::recursive);
    put(top / "ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu", "BADGED");
    source = top / "14ARP10";
    fs::copy(fs::path(AIC_FIXTURES) / "source", source, fs::copy_options::recursive);
    share = top / "archiso";
    fs::create_directories(share / "configs");
    fs::copy(fs::path(AIC_FIXTURES) / "baseline", share / "configs/baseline", fs::copy_options::recursive | fs::copy_options::copy_symlinks);
  }
};

Profile videos(const Repo& r, Sandbox& sb) {
  sb.host.env["HOME"] = r.top.string();
  return load_profile(find_profile(r.root, "videos"), r.source.string(), sb.host);
}

}  // namespace

// ---------------------------------------------------------------- foundations

AIC_TEST(sha256_vectors) {
  CHECK_EQ(sha256_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK_EQ(sha256_hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK_EQ(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  std::string million(1000000, 'a');
  CHECK_EQ(sha256_hex(million), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

AIC_TEST(json_roundtrip_and_layout) {
  auto v = json::parse("{\"b\": [1, 2.5, true, null, \"\\u00e9\\ud83d\\ude00\"], \"a\": {}, \"e\": []}");
  CHECK_EQ(json::dumps(v, 2),
           "{\n  \"b\": [\n    1,\n    2.5,\n    true,\n    null,\n    \"\\u00e9\\ud83d\\ude00\"\n  ],\n  \"a\": {},\n  \"e\": []\n}");
  CHECK_EQ(json::float_repr(1e16), "1e+16");
  CHECK_EQ(json::float_repr(0.00001), "1e-05");
  CHECK_EQ(json::float_repr(100.0), "100.0");
  CHECK_EQ(json::float_repr(0.5), "0.5");
  CHECK_EQ(json::dumps(json::parse("-0"), 2), "0");
}

AIC_TEST(json_error_messages_match_python) {
  auto msg = [](const std::string& s) {
    try { json::parse(s); } catch (const Error& e) { return std::string(e.what()); }
    return std::string("<ok>");
  };
  CHECK_EQ(msg(""), "Expecting value: line 1 column 1 (char 0)");
  CHECK_EQ(msg("{\"a\":1,}"), "Illegal trailing comma before end of object: line 1 column 7 (char 6)");
  CHECK_EQ(msg("[1 2]"), "Expecting ',' delimiter: line 1 column 4 (char 3)");
  CHECK_EQ(msg("\"a\nb\""), "Invalid control character at: line 1 column 3 (char 2)");
  CHECK_EQ(msg("{\n\"a\" 1}"), "Expecting ':' delimiter: line 2 column 5 (char 6)");
  CHECK_EQ(msg("1 2"), "Extra data: line 1 column 3 (char 2)");
}

AIC_TEST(toml_subset) {
  auto d = toml::parse("# c\nname = \"x\\ty\"  # tail\nn = 0x10\nlist = [\n  \"a\", # one\n  'b',\n]\nflag = true\nml = \"\"\"\nline1\nline2\\\n   joined\"\"\"\n");
  CHECK_EQ(d.find("name")->text(), "x\ty");
  CHECK_EQ(d.find("n")->as_int(), 16);
  CHECK_EQ(d.find("list")->items().size(), 2u);
  CHECK(d.find("flag")->as_bool());
  CHECK_EQ(d.find("ml")->text(), "line1\nline2joined");
  CHECK_THROWS(toml::parse("[table]\n"), "TOMLDecodeError");
  CHECK_THROWS(toml::parse("a = 1\na = 2\n"), "TOMLDecodeError");
  CHECK_THROWS(toml::parse("a = {b = 1}\n"), "TOMLDecodeError");
  CHECK_THROWS(toml::parse("a = \"unterminated\n"), "TOMLDecodeError");
  CHECK_THROWS(toml::parse("a = 1 b = 2\n"), "TOMLDecodeError");
}

AIC_TEST(python_text_helpers) {
  CHECK_EQ(py::splitlines("a\nb\r\nc\x0b" "d\xc2\x85" "e\n"), (std::vector<std::string>{"a", "b", "c", "d", "e"}));
  CHECK_EQ(py::splitlines("a\n\nb"), (std::vector<std::string>{"a", "", "b"}));
  CHECK_EQ(py::strip(" \t\xc2\xa0x y\xe2\x80\x83\n"), "x y");
  CHECK_EQ(py::rstrip("abc \n"), "abc");
  CHECK_EQ(py::repr("it's"), "\"it's\"");
  CHECK_EQ(py::repr("a'b\"c"), "'a\\'b\"c'");
  CHECK_EQ(py::oct(0440), "0o440");
  CHECK_EQ(py::universal_newlines("a\r\nb\rc\n"), "a\nb\nc\n");
  CHECK(!py::valid_utf8("\xff"));
  CHECK_EQ(py::decode_ignore("a\xff" "b"), "ab");
}

AIC_TEST(util_helpers) {
  CHECK_EQ(human_size(0), "0 B");
  CHECK_EQ(human_size(1023), "1023 B");
  CHECK_EQ(human_size(1024), "1.0 KiB");
  CHECK_EQ(human_size(12ULL << 30), "12.0 GiB");
  CHECK_EQ(human_size(1536), "1.5 KiB");
  CHECK_EQ(dedupe({"a", "b", "a", "c", "b"}), (std::vector<std::string>{"a", "b", "c"}));
  CHECK_EQ(pstr("/a//b/./c/"), "/a/b/c");
  CHECK_EQ(pstr(""), ".");
  FakeHost host;
  host.env["HOME"] = "/home/x/";
  CHECK_EQ(expand_user("~/code", host), "/home/x/code");
  CHECK_EQ(expand_user("~", host), "/home/x");
  CHECK_EQ(expand_user("rel", host), "rel");
  CHECK_EQ(json::strip_jsonc("{\"a\": \"x // y\", /* c */ \"b\": 1 // t\n}"), "{\"a\": \"x // y\",  \"b\": 1 \n}");
}

AIC_TEST(resolve_follows_symlinks_and_dotdot) {
  fs::path t = scratch("resolve");
  fs::create_directories(t / "real/sub");
  fs::create_symlink(t / "real", t / "link");
  FakeHost host;
  CHECK_EQ(resolve(t / "link/sub/../x", host).string(), (fs::weakly_canonical(t) / "real/x").string());
  CHECK_EQ(resolve(t / "missing/a/../b", host).string(), (fs::weakly_canonical(t) / "missing/b").string());
}

// ---------------------------------------------------------------- profiles

AIC_TEST(real_profile_loads) {
  Sandbox sb;
  Repo r("profile");
  Profile p = videos(r, sb);
  CHECK_EQ(p.name, "videos");
  CHECK_EQ(p.machines.size(), 2u);
  CHECK_EQ(p.machines[0].name, "lenovo");
  CHECK_EQ(p.machines[1].name, "acer");
  CHECK_EQ(p.machines[0].kernel_params[0], "minerva.machine=lenovo");
  CHECK_EQ(p.iso_name, "minerva-live");
  CHECK_EQ(p.boot_timeout, 30);
  CHECK_EQ(p.source_dir.string(), fs::weakly_canonical(r.source).string());
  CHECK(p.badged_binary.has_value());
  CHECK(std::find(p.packages.begin(), p.packages.end(), "firefox") != p.packages.end());
  CHECK_EQ(p.machine_packages["acer"][0], "vulkan-intel");
  CHECK_EQ(p.all_packages().size(), p.packages.size() + 7);
  CHECK_EQ(available_machines(r.root), (std::vector<std::string>{"acer", "lenovo"}));
  CHECK_EQ(list_profiles(r.root).size(), 1u);
  CHECK_THROWS(find_profile(r.root, "nope"), "FileNotFoundError");
}

AIC_TEST(profile_source_precedence_and_defaults) {
  Sandbox sb;
  Repo r("profile_src");
  sb.host.env["HOME"] = "/home/h";
  sb.host.env["MINERVA_SOURCE"] = "/env/source";
  fs::path file = find_profile(r.root, "videos");
  CHECK_EQ(load_profile(file, std::nullopt, sb.host).source_dir.string(), "/env/source");
  CHECK_EQ(load_profile(file, std::string("/cli/source"), sb.host).source_dir.string(), "/cli/source");
  sb.host.env.erase("MINERVA_SOURCE");
  CHECK_EQ(load_profile(file, std::string(""), sb.host).source_dir.string(), "/home/h/code/vacamu/14ARP10");
  put(r.root / "profiles/min.toml", "packages = \"only\"\nboot_timeout = \"7\"\nname = 5\n");
  Profile m = load_profile(r.root / "profiles/min.toml", std::string("/s"), sb.host);
  CHECK_EQ(m.name, "5");
  CHECK_EQ(m.iso_label, "MINERVA");
  CHECK_EQ(m.packages, (std::vector<std::string>{"only"}));
  CHECK_EQ(m.boot_timeout, 7);
  CHECK_EQ(m.machines.size(), 2u);  // no "machines" key: every machine file, sorted
  put(r.root / "profiles/badtype.toml", "packages = 5\n");
  CHECK_THROWS(load_profile(r.root / "profiles/badtype.toml", std::string("/s"), sb.host), "TypeError");
  put(r.root / "profiles/badint.toml", "boot_timeout = \"x\"\n");
  CHECK_THROWS(load_profile(r.root / "profiles/badint.toml", std::string("/s"), sb.host), "ValueError");
  put(r.root / "profiles/nomach.toml", "machines = [\"ghost\"]\n");
  CHECK_THROWS(load_profile(r.root / "profiles/nomach.toml", std::string("/s"), sb.host), "FileNotFoundError");
}

// ---------------------------------------------------------------- render

AIC_TEST(sway_idle_patch) {
  CHECK_EQ(patch_sway_idle("a\nexec swayidle -w \\\n  timeout 1 x \\\n  resume y\nb\n\n\n"), "a\nb\n");
  CHECK_EQ(patch_sway_idle("exec swayidle one\nkeep\nmore\n"), "more\n");  // quirk kept: a one-line block eats the next line
  CHECK_EQ(patch_sway_idle("x\n  exec swayidle indented\n"), "x\n  exec swayidle indented\n");
  CHECK_EQ(patch_sway_idle(""), "\n");
  CHECK_EQ(patch_waybar("\"pwvucontrol\" pwvucontrol"), "\"pavucontrol\" pwvucontrol");
  CHECK_EQ(fill("a @@X@@ b @@X@@ @@Y@@", "X", "1"), "a 1 b 1 @@Y@@");
}

AIC_TEST(render_layout_with_fakes) {
  Sandbox sb;
  Repo r("render");
  Profile p = videos(r, sb);
  fs::path build = r.top / "build1";
  fs::create_directories(build);
  // cc is not scripted: the compile fails as if the compiler were missing, so the prebuilt binary is used.
  fs::path pd = render(sb.sv, p, build, r.share / "configs/../", {});
  CHECK_EQ(pd.string(), (build / "profile").string());
  CHECK(sb.runner.calls.size() >= 1);
  for (const auto& c : sb.runner.calls) CHECK(c[0] == "git" || c[0] == "cc");  // nothing else is ever run
  CHECK_EQ(slurp(pd / "airootfs/usr/bin/badged"), "BADGED");
  CHECK_EQ(mode_of(pd / "airootfs/usr/bin/badged"), 0755u);
  CHECK(slurp(pd / "airootfs/etc/shadow").rfind("root:!", 0) == 0);
  CHECK_EQ(mode_of(pd / "airootfs/etc/shadow"), 0400u);
  CHECK_EQ(mode_of(pd / "airootfs/etc/sudoers.d/10-live"), 0440u);
  CHECK(fs::is_symlink(pd / "airootfs/etc/localtime"));
  CHECK_EQ(fs::read_symlink(pd / "airootfs/etc/localtime").string(), "/usr/share/zoneinfo/UTC");
  CHECK_EQ(slurp(pd / "airootfs/etc/skel/.config/waybar/clock-iso"), "PREBUILT-CLOCK-ISO\n");
  std::string loader = slurp(pd / "efiboot/loader/loader.conf");
  CHECK_EQ(loader, "timeout 30\ndefault 10-lenovo.conf\neditor yes\nauto-firmware no\n");
  std::string entry = slurp(pd / "efiboot/loader/entries/20-acer.conf");
  CHECK(entry.find("options archisobasedir=%INSTALL_DIR% archisosearchuuid=%ARCHISO_UUID% cow_spacesize=4G console=tty0 console=ttyS0,115200 minerva.machine=acer\n") != std::string::npos);
  std::string sway = slurp(pd / "airootfs/etc/minerva/sway/acer.conf");
  CHECK(sway.find("exec swayidle") == std::string::npos);
  CHECK(sway.find("output eDP-1 disable") != std::string::npos);
  std::string lenovo = slurp(pd / "airootfs/etc/minerva/sway/lenovo.conf");
  CHECK(lenovo.find('\r') == std::string::npos);  // universal newlines on read
  std::string def = slurp(pd / "airootfs/etc/minerva/sway/default.conf");
  CHECK(def.find("(no machine layout selected)") != std::string::npos);
  CHECK(def.find("# >>> machine-specific\n# (no machine layout selected)\n# <<< machine-specific") != std::string::npos);
  CHECK(def.find("include /etc/minerva/sway/machine.conf") == std::string::npos);
  std::string waybar = slurp(pd / "airootfs/etc/skel/.config/waybar/config.jsonc");
  CHECK(waybar.find("pwvucontrol") == std::string::npos);
  CHECK(waybar.find("pavucontrol") != std::string::npos);
  // baseline cleanup
  CHECK(!fs::exists(pd / "grub"));
  CHECK(!fs::exists(pd / "airootfs/etc/ssh"));
  CHECK(!fs::is_symlink(pd / "airootfs/etc/systemd/system/multi-user.target.wants/sshd.service"));
  CHECK(!fs::is_symlink(pd / "airootfs/etc/systemd/system/multi-user.target.wants/hv_kvp_daemon.service"));
  CHECK(fs::is_symlink(pd / "airootfs/etc/systemd/system/multi-user.target.wants/keepme.service"));
  CHECK(!fs::exists(pd / "efiboot/loader/entries/01-archiso-linux.conf"));
  CHECK_EQ(slurp(pd / "airootfs/root/.zlogin"), "KEEP\n");
  // the streamer folder never reaches the snapshot
  CHECK(!fs::exists(build / "source/streamer"));
  auto manifest = json::parse(slurp(build / "source/MANIFEST.json"));
  CHECK_EQ(manifest.find("created")->text(), "2026-12-26T12:34:56+00:00");
  CHECK(manifest.find("files")->find("sway/base.conf") != nullptr);
  CHECK(manifest.find("files")->find("waybar/clock-iso") != nullptr);
  // the pacman cache path is only in the build-host copy
  CHECK(slurp(pd / "pacman.conf").find("CacheDir = ") != std::string::npos);
  CHECK(slurp(pd / "airootfs/etc/pacman.conf").find("CacheDir") == std::string::npos);
  // packages: the four required ones come first, in the order the original produced
  std::string pk = slurp(pd / "packages.x86_64");
  CHECK(pk.find("# machine: acer\nvulkan-intel\n") != std::string::npos);
}

AIC_TEST(render_compiles_clock_with_cc_when_available) {
  Sandbox sb;
  Repo r("render_cc");
  Profile p = videos(r, sb);
  sb.runner.on_run = [](const std::vector<std::string>& argv, const CommandOptions&) {
    CommandResult res;
    if (argv[0] == "cc") py::write_bytes(argv[5], "COMPILED");
    else res.returncode = 128;  // git: not a repository
    return res;
  };
  fs::path pd = render(sb.sv, p, r.top / "b", r.share, {});
  CHECK_EQ(slurp(pd / "airootfs/etc/skel/.config/waybar/clock-iso"), "COMPILED");
  bool saw_cc = false;
  for (const auto& c : sb.runner.calls)
    if (c[0] == "cc") {
      saw_cc = true;
      CHECK_EQ(c[1], "-O2");
      CHECK_EQ(c[2], "-march=x86-64");
    }
  CHECK(saw_cc);
  auto manifest = json::parse(slurp(r.top / "b/source/MANIFEST.json"));
  CHECK(manifest.find("git")->find("commit") == nullptr);  // not a repository: only the path
}

AIC_TEST(render_error_paths) {
  Sandbox sb;
  Repo r("render_err");
  Profile p = videos(r, sb);
  // missing source file
  fs::remove(r.source / "foot/foot.ini");
  CHECK_THROWS(render(sb.sv, p, r.top / "b1", r.share, {}), "FileNotFoundError");
  put(r.source / "foot/foot.ini", "x");
  // missing machine markers
  put(r.source / "sway/base.conf", "no markers here\n");
  CHECK_THROWS(render(sb.sv, p, r.top / "b2", r.share, {}), "ValueError");
  fs::copy_file(fs::path(AIC_FIXTURES) / "source/sway/base.conf", r.source / "sway/base.conf", fs::copy_options::overwrite_existing);
  // invalid waybar JSON after patching
  put(r.source / "waybar/config.jsonc", "{ \"a\": }");
  try {
    render(sb.sv, p, r.top / "b3", r.share, {});
    CHECK(false);
  } catch (const Error& e) {
    CHECK_EQ(e.python_class(), "ValueError");
    CHECK(std::string(e.what()).find("waybar config is not valid JSON after patching: Expecting value") == 0);
  }
  fs::copy_file(fs::path(AIC_FIXTURES) / "source/waybar/config.jsonc", r.source / "waybar/config.jsonc", fs::copy_options::overwrite_existing);
  // no badged binary
  fs::remove(r.top / "ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu");
  CHECK_THROWS(render(sb.sv, p, r.top / "b4", r.share, {}), "FileNotFoundError");
  put(r.top / "ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu", "BADGED");
  // missing source directory
  Profile q = p;
  q.source_dir = r.top / "nowhere";
  CHECK_THROWS(render(sb.sv, q, r.top / "b5", r.share, {}), "FileNotFoundError");
  // no machines
  Profile none = p;
  none.machines.clear();
  CHECK_THROWS(render(sb.sv, none, r.top / "b6", r.share, {}), "ValueError");
}

// ---------------------------------------------------------------- toolchain, build

namespace {
fs::path fake_toolchain(const fs::path& top) {
  fs::path root = top / "toolchain";
  put(root / "usr/bin/mkarchiso", "", 0755);
  fs::create_directories(root / "usr/lib");
  return root;
}
}  // namespace

AIC_TEST(toolchain_lookup_env_and_share) {
  Sandbox sb;
  fs::path top = scratch("toolchain");
  fs::path root = fake_toolchain(top);
  sb.host.env["PATH"] = "/usr/bin";
  CHECK_EQ(find_toolchain(sb.host, top, root.string(), {}).string(), fs::weakly_canonical(root).string());
  CHECK_THROWS(find_toolchain(sb.host, top, std::nullopt, {}), "FileNotFoundError");
  CHECK_THROWS(find_toolchain(sb.host, top, std::string("/nonexistent/x"), {top / "empty"}), "FileNotFoundError");
  put(top / "build/toolchain/bin/mkarchiso", "", 0755);  // rootless layout without usr/
  CHECK_EQ(find_toolchain(sb.host, top, std::nullopt, {}).string(), (fs::weakly_canonical(top) / "build/toolchain").string());
  Env env = toolchain_env(sb.host, root);
  CHECK_EQ(env["PATH"], (root / "usr/bin").string() + ":/usr/bin");
  CHECK_EQ(env["LD_LIBRARY_PATH"], (root / "usr/lib").string());
  CHECK_EQ(env["LC_ALL"], "C.UTF-8");
  sb.host.env["LC_ALL"] = "es_ES.UTF-8";
  sb.host.env["PATH"] = "";
  Env env2 = toolchain_env(sb.host, root);
  CHECK_EQ(env2["LC_ALL"], "es_ES.UTF-8");
  CHECK_EQ(env2["PATH"], (root / "usr/bin").string() + ":");
  CHECK_THROWS(toolchain_share(root, top / "no-share"), "FileNotFoundError");
  fs::create_directories(root / "usr/share/archiso/configs/baseline");
  CHECK_EQ(toolchain_share(root, top / "no-share").string(), (root / "usr/share/archiso").string());
}

AIC_TEST(stream_command_splits_lines_like_a_text_pipe) {
  Sandbox sb;
  fs::path t = scratch("stream");
  sb.runner.on_stream = [](const std::vector<std::string>&, const Env*, const std::function<void(std::string_view)>& emit) {
    emit("one\r");
    emit("\ntwo\rthr");
    emit("ee\r\nfour");
    return 0;
  };
  Env env;
  int rc = stream_command(sb.sv, {"x", "y"}, env, t / "logs/a.log");
  CHECK_EQ(rc, 0);
  CHECK_EQ(sb.out.str(), "$ x y\none\ntwo\nthree\nfour");
  CHECK_EQ(slurp(t / "logs/a.log"), "$ x y\none\ntwo\nthree\nfour");
}

namespace {
void script_mkarchiso(Sandbox& sb, const fs::path& iso, int rc) {
  sb.runner.on_stream = [iso, rc](const std::vector<std::string>& argv, const Env*, const std::function<void(std::string_view)>& emit) {
    CHECK_EQ(argv[0], "/fake/bin/mkarchiso");
    CHECK_EQ(argv[1], "-v");
    emit("building\n");
    if (rc == 0) put(iso, "ISOBYTES");
    return rc;
  };
  sb.runner.on_run = [](const std::vector<std::string>& argv, const CommandOptions&) {
    CommandResult r;
    r.out = argv[0] + " 1.0\n";
    return r;
  };
}
}  // namespace

AIC_TEST(build_iso_with_fake_mkarchiso) {
  Sandbox sb;
  Repo r("build");
  Profile p = videos(r, sb);
  sb.host.tools = {"mkarchiso"};
  fs::path tc = fake_toolchain(r.top);
  fs::path build = r.top / "bld", out = r.top / "out";
  fs::create_directories(build / "source");
  put(build / "source/MANIFEST.json", "{\"x\": 1}");
  script_mkarchiso(sb, out / "minerva-live-2026.12.26-x86_64.iso", 0);
  fs::path iso = build_iso(sb.sv, p, build / "profile", build, out, tc);
  CHECK_EQ(iso.filename().string(), "minerva-live-2026.12.26-x86_64.iso");
  CHECK_EQ(slurp(out / (iso.filename().string() + ".sha256")), sha256_hex("ISOBYTES") + "  " + iso.filename().string() + "\n");
  auto m = json::parse(slurp(out / (iso.filename().string() + ".json")));
  CHECK_EQ(m.find("profile")->text(), "videos");
  CHECK_EQ(m.find("size")->as_int(), 8);
  CHECK_EQ(m.find("source")->find("x")->as_int(), 1);
  CHECK_EQ(m.find("machines")->items().size(), 2u);
  CHECK_EQ(m.find("toolchain")->find("versions")->find("xorriso")->text(), "xorriso 1.0");
  CHECK(fs::is_directory(build / "work"));
  CHECK(fs::exists(build / "logs/mkarchiso.log"));
  // failure
  Sandbox sb2;
  sb2.host.env = sb.host.env;
  sb2.host.tools = {"mkarchiso"};
  script_mkarchiso(sb2, out / "other.iso", 3);
  CHECK_THROWS(build_iso(sb2.sv, p, build / "profile", build, out / "o2", tc), "RuntimeError");
  // success without an ISO
  Sandbox sb3;
  sb3.host.tools = {"mkarchiso"};
  sb3.runner.on_stream = [](const std::vector<std::string>&, const Env*, const std::function<void(std::string_view)>&) { return 0; };
  CHECK_THROWS(build_iso(sb3.sv, p, build / "profile", build, out / "o3", tc), "FileNotFoundError");
  // no mkarchiso on the toolchain PATH
  Sandbox sb4;
  CHECK_THROWS(build_iso(sb4.sv, p, build / "profile", build, out / "o4", tc), "FileNotFoundError");
}

AIC_TEST(free_space_check) {
  Sandbox sb;
  sb.host.free_value = 11ULL << 30;
  try {
    check_free_space(sb.sv, "/a", "/b");
    CHECK(false);
  } catch (const Error& e) {
    CHECK_EQ(std::string(e.what()), "not enough free space: 11.0 GiB available, need at least 12 GiB");
  }
  sb.host.free_value = 12ULL << 30;
  check_free_space(sb.sv, "/a", "/b");
  check_free_space(sb.sv, "/a", "/b", 1);
}

// ---------------------------------------------------------------- checks

AIC_TEST(doctor_reports_without_crashing) {
  Sandbox sb;
  Repo r("doctor");
  Profile p = videos(r, sb);
  fs::path tc = fake_toolchain(r.top);
  fs::create_directories(tc / "usr/share/archiso/configs/baseline");
  sb.host.env["PATH"] = "/usr/bin";
  sb.host.tools = {"mkarchiso", "xorriso", "mksquashfs", "mkfs.fat", "mcopy", "mmd", "pacman", "pacstrap", "arch-chroot", "unshare"};
  sb.runner.on_run = [](const std::vector<std::string>& argv, const CommandOptions&) {
    CommandResult res;
    CHECK_EQ(argv[0], "unshare");
    return res;
  };
  DoctorResult d = doctor(sb.sv, r.root, p, tc.string());
  CHECK(d.ok == false);  // qemu is not among the fake tools: an optional line fails, as in the original
  bool saw_toolchain = false;
  for (const auto& n : d.notes) {
    if (n.rfind("ok    toolchain: ", 0) == 0) saw_toolchain = true;
    if (n.rfind("FAIL  ", 0) == 0) CHECK(n.rfind("FAIL  optional missing: ", 0) == 0);  // nothing else fails
  }
  CHECK(saw_toolchain);
  CHECK_EQ(d.notes[0], "ok    source: " + p.source_dir.string());
  // nothing found
  Sandbox sb2;
  DoctorResult bad = doctor(sb2.sv, r.root, p, std::string("/nonexistent"));
  CHECK(!bad.ok);
  bool saw = false;
  for (const auto& n : bad.notes) if (n.rfind("FAIL  toolchain: mkarchiso not found", 0) == 0) saw = true;
  CHECK(saw);
}

AIC_TEST(validate_rendered_with_fake_bash) {
  Sandbox sb;
  Repo r("validate");
  Profile p = videos(r, sb);
  fs::path pd = render(sb.sv, p, r.top / "b", r.share, {});
  sb.runner.calls.clear();
  sb.runner.on_run = [](const std::vector<std::string>& argv, const CommandOptions&) {
    CommandResult res;
    if (argv[0] == "sway") return res;
    CHECK_EQ(argv[0], "bash");
    CHECK_EQ(argv[1], "-n");
    std::string text = py::read_bytes(argv[2]);
    if (text.find("SYNTAXERR") != std::string::npos) { res.returncode = 2; res.err = argv[2] + ": line 1: syntax error\n"; }
    return res;
  };
  ValidationResult ok = validate_rendered(sb.sv, p, pd);
  CHECK(ok.errors.empty());
  CHECK_EQ(ok.notes[0], "ok    profiledef.sh syntax");
  CHECK_EQ(ok.notes[1], "skip  sway validate lenovo (sway not installed)");
  CHECK_EQ(ok.notes.back(), "ok    checked 2 streamer secret(s) are absent");
  // sway present and failing for one machine
  sb.host.tools = {"sway"};
  fs::path bash_script = pd / "airootfs/usr/local/bin/minerva-session";
  put(bash_script, "SYNTAXERR\n");
  fs::remove(pd / "airootfs/etc/minerva/sway/acer.conf");
  ValidationResult bad = validate_rendered(sb.sv, p, pd);
  CHECK_EQ(bad.errors.size(), 2u);  // sway validate is also faked as rc 0 (CommandResult default)
  put(pd / "airootfs/etc/skel/.bashrc", "echo FAKE-TOKEN-0123456789\n");
  ValidationResult leak = validate_rendered(sb.sv, p, pd);
  bool found = false;
  for (const auto& e : leak.errors) if (e == "secret leaked into rendered file: " + (pd / "airootfs/etc/skel/.bashrc").string()) found = true;
  CHECK(found);
  // broken waybar JSON
  put(pd / "airootfs/etc/skel/.config/waybar/config.jsonc", "{\"a\": 1,}");
  ValidationResult jb = validate_rendered(sb.sv, p, pd);
  bool wb = false;
  for (const auto& e : jb.errors) if (e == "waybar config: Illegal trailing comma before end of object: line 1 column 8 (char 7)") wb = true;
  CHECK(wb);
}

// ---------------------------------------------------------------- verify

AIC_TEST(verify_iso_with_fake_extraction) {
  Sandbox sb;
  fs::path top = scratch("verify");
  fs::path tc = fake_toolchain(top);
  fs::path iso = top / "x.iso";
  put(iso, "ISO");
  sb.host.env["PATH"] = "/usr/bin";
  sb.host.tools = {"xorriso", "unsquashfs"};
  sb.runner.on_run = [&](const std::vector<std::string>& argv, const CommandOptions& opt) {
    CommandResult res;
    CHECK(opt.env != nullptr);  // the toolchain environment is always passed
    if (argv[0] == "/fake/bin/xorriso") {
      fs::path dst = argv.back();
      std::string src = argv[argv.size() - 2];
      fs::create_directories(dst.parent_path());
      if (src == "/loader") {
        put(dst / "loader.conf", "timeout 0\n");
        put(dst / "entries/10-a.conf", "options minerva.machine=a\n");
        put(dst / "entries/20-b.conf", "options nothing\n");
      } else {
        put(dst, "x");
      }
    } else if (argv[0] == "/fake/bin/unsquashfs") {
      fs::path root = argv[3];
      put(root / "etc/passwd", "live:x:1000\n");
      put(root / "etc/shadow", "root:!::0\n");
      put(root / "etc/sudoers.d/10-live", "live ALL=(ALL) NOPASSWD: ALL\n", 0644);
      put(root / "usr/bin/badged", "b", 0755);
      put(root / "etc/pacman.d/hooks/99-x.hook", "h");
    } else {
      res.returncode = 9;
    }
    return res;
  };
  VerifyResult v = verify_iso(sb.sv, iso, top / "vd", tc.string(), top);
  CHECK_EQ(v.verify_dir.string(), (top / "vd").string());
  auto has = [](const std::vector<std::string>& l, const std::string& s) { return std::find(l.begin(), l.end(), s) != l.end(); };
  CHECK(has(v.notes, "ok    live user entry"));
  CHECK(has(v.notes, "ok    mode 0o755 usr/bin/badged"));
  CHECK(has(v.errors, "mode 0o644 for etc/sudoers.d/10-live, expected 0o440"));
  CHECK(has(v.errors, "build-only pacman hooks still present: ['99-x.hook']"));
  CHECK(has(v.errors, "boot entry lacks minerva.machine: 20-b.conf"));
  CHECK(has(v.errors, "missing Lenovo sway layout: etc/minerva/sway/lenovo.conf"));
  CHECK(has(v.notes, "ok    boot entry: 10-a.conf"));
  // a second run goes to a time-stamped folder instead of overwriting
  VerifyResult v2 = verify_iso(sb.sv, iso, top / "vd", tc.string(), top);
  CHECK_EQ(v2.verify_dir.filename().string(), "vd-20261226T123456");
  // ISO missing
  VerifyResult none = verify_iso(sb.sv, top / "missing.iso", top / "vd9", tc.string(), top);
  CHECK_EQ(none.errors.size(), 1u);
  CHECK(none.errors[0].rfind("ISO not found: ", 0) == 0);
  // xorriso fails
  Sandbox sb2;
  sb2.host.tools = {"xorriso", "unsquashfs"};
  sb2.runner.on_run = [](const std::vector<std::string>&, const CommandOptions&) {
    CommandResult res; res.returncode = 1; res.err = " boom \n"; return res;
  };
  try {
    verify_iso(sb2.sv, iso, top / "vd2", tc.string(), top);
    CHECK(false);
  } catch (const Error& e) {
    CHECK_EQ(e.python_class(), "RuntimeError");
    CHECK_EQ(std::string(e.what()), "xorriso extract /arch/x86_64/airootfs.sfs: boom");
  }
}

// ---------------------------------------------------------------- usb

namespace {
const char* kLsblk = R"({"blockdevices":[
 {"name":"sda","path":"/dev/sda","size":"29.7G","type":"disk","tran":"usb","model":"SanDisk ","serial":"AB1","mountpoints":[null],
  "children":[{"name":"sda1","type":"part","mountpoints":["/run/media/u/M"]}]},
 {"name":"sdb","path":"/dev/sdb","size":"1T","type":"disk","tran":"sata","model":"Big","mountpoints":[null]},
 {"name":"sdc","path":"DEVPATH","size":"8G","type":"disk","tran":"usb","model":null,"serial":"S","mountpoints":[null]}]})";

void script_lsblk(Sandbox& sb, const std::string& devpath, std::vector<std::string>* dd = nullptr) {
  sb.host.tools = {"lsblk"};
  sb.runner.on_run = [=](const std::vector<std::string>& argv, const CommandOptions& opt) {
    CommandResult res;
    if (argv[0] == "lsblk") res.out = py::replace_all(kLsblk, "DEVPATH", devpath);
    else if (argv[0] == "sudo" || argv[0] == "dd") { if (dd) *dd = argv; CHECK(!opt.capture); }
    else if (argv[0] == "sync") {}
    else res.returncode = 99;
    return res;
  };
}
}  // namespace

AIC_TEST(usb_listing_and_burn_guards) {
  Sandbox sb;
  fs::path top = scratch("usb");
  fs::path iso = top / "a.iso";
  put(iso, "ISO");
  fs::path dev = top / "fakedev";  // a regular file standing in for the block device
  put(dev, "");
  script_lsblk(sb, dev.string());
  CHECK_EQ(print_usb_disks(sb.sv), 0);
  CHECK(sb.out.str().rfind("DEVICE ", 0) == 0);
  CHECK(sb.out.str().find("/dev/sda          29.7G  SanDisk                      /run/media/u/M\n") != std::string::npos);
  // not a block device
  CHECK_THROWS(burn(sb.sv, iso, dev, true), "RuntimeError");
  sb.host.block_device = true;
  // a block device that lsblk does not list as USB
  put(top / "other", "");
  CHECK_THROWS(burn(sb.sv, iso, top / "other", true), "RuntimeError");
  // stat failure
  CHECK_THROWS(burn(sb.sv, iso, top / "missing", true), "RuntimeError");
  CHECK_THROWS(burn(sb.sv, top / "no.iso", dev, true), "FileNotFoundError");
  // wrong confirmation aborts, nothing is written
  sb.in.str("nope\n");
  sb.out.str("");
  CHECK_EQ(burn(sb.sv, iso, dev, false), 1);
  CHECK(sb.out.str().find("Aborted.\n") != std::string::npos);
  for (const auto& c : sb.runner.calls) CHECK(c[0] != "dd" && c[0] != "sudo");
  // end of input is an error, not a silent yes
  sb.in.clear();
  sb.in.str("");
  CHECK_THROWS(burn(sb.sv, iso, dev, false), "EOFError");
  // right confirmation: sudo dd, then sync
  std::vector<std::string> dd;
  script_lsblk(sb, dev.string(), &dd);
  sb.in.clear();
  sb.in.str(dev.string() + " \n");
  CHECK_EQ(burn(sb.sv, iso, dev, false), 0);
  CHECK_EQ(dd, (std::vector<std::string>{"sudo", "dd", "if=" + iso.string(), "of=" + dev.string(), "bs=4M", "conv=fsync", "status=progress"}));
  CHECK_EQ(sb.runner.calls.back(), (std::vector<std::string>{"sync"}));
  // root does not use sudo; a failing dd is reported
  sb.host.euid_value = 0;
  burn(sb.sv, iso, dev, true);
  CHECK_EQ(dd[0], "dd");
}

AIC_TEST(usb_refuses_mounted_disk) {
  Sandbox sb;
  fs::path top = scratch("usb2");
  fs::path iso = top / "a.iso";
  put(iso, "ISO");
  put(top / "sda", "");
  // the disk path equals the fake file path, and it has a mounted child
  std::string text = R"({"blockdevices":[{"path":")" + (top / "sda").string() +
                     R"(","type":"disk","tran":"usb","children":[{"mountpoints":["/mnt"]}]}]})";
  sb.host.tools = {"lsblk"};
  sb.host.block_device = true;
  sb.runner.on_run = [&](const std::vector<std::string>& argv, const CommandOptions&) {
    CommandResult res;
    if (argv[0] == "lsblk") res.out = text;
    return res;
  };
  try {
    burn(sb.sv, iso, top / "sda", true);
    CHECK(false);
  } catch (const Error& e) {
    CHECK_EQ(std::string(e.what()), (top / "sda").string() + " is mounted at /mnt; unmount it first");
  }
  for (const auto& c : sb.runner.calls) CHECK(c[0] == "lsblk");
  // lsblk missing
  Sandbox sb2;
  CHECK_THROWS(usb_disks(sb2.sv), "RuntimeError");
}

AIC_TEST(real_runner_runs_only_what_it_is_told) {
  // The one test that starts real processes: /bin/true-style, harmless, no PATH of the host used for a
  // build tool. It proves the real CommandRunner reports exit codes, output and a missing program.
  CommandRunner& r = real_runner();
  CommandResult ok = r.run({"/bin/sh", "-c", "printf 'a\\r\\nb'; printf err >&2; exit 3"}, CommandOptions{});
  CHECK_EQ(ok.returncode, 3);
  CHECK_EQ(ok.out, "a\nb");
  CHECK_EQ(ok.err, "err");
  CHECK_THROWS(r.run({"/nonexistent/program-aic"}, CommandOptions{}), "FileNotFoundError");
  Env env = {{"PATH", "/bin:/usr/bin"}};
  CommandOptions opt;
  opt.env = &env;
  CommandResult e = r.run({"sh", "-c", "echo $PATH"}, opt);
  CHECK_EQ(e.out, "/bin:/usr/bin\n");
  std::string streamed;
  int rc = r.stream({"/bin/sh", "-c", "echo out; echo err >&2; exit 2"}, nullptr, [&](std::string_view s) { streamed.append(s); });
  CHECK_EQ(rc, 2);
  CHECK(streamed.find("out") != std::string::npos && streamed.find("err") != std::string::npos);
  CHECK_EQ(real_host().which("sh", std::string("/nonexistent:/bin")).value_or(""), "/bin/sh");
}

int main(int argc, char** argv) { return aict::run_all(argc, argv); }
