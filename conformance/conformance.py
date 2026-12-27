#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Conformance of the C++ core (src_ArchIsoBuilder) against the Python reference (reference_python).

Every scenario is run twice on the same OFFLINE fixtures:
  1. in this process on the Python reference, with subprocess/shutil.which/clock/euid/free space patched;
  2. by the C++ tool aic_scenario, which answers external programs from its own scripted fake.
Both produce a transcript (stdout, stderr, the commands that would have run, the returned data) and leave
files in the same folders; transcripts and trees (path, type, mode, content hash, symlink target) must be
identical byte for byte.

SAFETY: nothing here builds an ISO. mkarchiso, xorriso, unsquashfs, pacman, sudo, dd, lsblk, qemu, cc and git
are never started: subprocess.run/Popen and shutil.which are replaced before any reference code runs, and the
C++ side never starts a process. Everything is written under AIC_TMP (a scratch folder).
"""
from __future__ import annotations

import builtins
import contextlib
import hashlib
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import time
import tomllib
import traceback
from pathlib import Path

HERE = Path(__file__).resolve().parent
TEST_ROOT = HERE.parent
REF = TEST_ROOT / "reference_python"
SRC = Path(os.environ.get("AIC_SRC_DIR") or TEST_ROOT.parent / "src_ArchIsoBuilder")
SCENARIO = os.environ.get("AIC_SCENARIO")
TMP = Path(os.environ.get("AIC_TMP") or __import__("tempfile").mkdtemp(prefix="aic-conformance-"))
FIX = HERE / "fixtures"

sys.path.insert(0, str(REF))
from archiso_creation import build, checks, profiles, render, usb, util, verify  # noqa: E402

MSG_CLASSES_NO_TEXT = {"TOMLDecodeError", "UnicodeDecodeError"}
CLOCK = (2026, 12, 26, 12, 34, 56)


# ------------------------------------------------------------------------------------------ world
def copytree(src, dst):
    shutil.copytree(src, dst, symlinks=True)


def wtext(path: Path, text: str, mode: int = 0o644) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() or path.is_symlink():
        path.unlink()
    path.write_bytes(text.encode("utf-8"))
    path.chmod(mode)


def build_world(base: Path) -> Path:
    w = base / "world"
    if w.exists():
        shutil.rmtree(w)
    repo = w / "src_ArchIsoBuilder"
    copytree(SRC / "profiles", repo / "profiles")
    copytree(SRC / "assets", repo / "assets")
    wtext(w / "ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu", "BADGED\n")
    copytree(FIX / "source", w / "14ARP10")
    wtext(w / "14ARP10/sway/generated/zeta.conf", "# zeta\noutput Z-1 enable\n")
    # a miniature archiso share (configs/baseline) inside a fake toolchain root
    tc = w / "toolchain"
    copytree(FIX / "baseline", tc / "usr/share/archiso/configs/baseline")
    (tc / "usr/share/archiso/configs/baseline/airootfs/root").chmod(0o700)
    for name in ("mkarchiso", "xorriso", "mksquashfs", "mkfs.fat", "mcopy", "mmd"):
        wtext(tc / "usr/bin" / name, "", 0o755)
    (tc / "usr/lib").mkdir(parents=True, exist_ok=True)
    (tc / "usr/lib64").mkdir(parents=True, exist_ok=True)
    wtext(w / "toolchain_rootless/bin/mkarchiso", "", 0o755)
    # extra profiles and machines
    P = repo / "profiles"
    wtext(P / "machines/zeta.toml",
          'title = "3. Zeta \\u00e9"\ndmi = "*ZETA*"\nboot_order = 0x05\nkernel_params = "single_param"\n'
          'packages = ["vulkan-radeon", "pkg-z", "pkg-z"]\nsway = "sway/generated/lenovo.conf"\n')
    wtext(P / "edge.toml",
          'name = "edge \\"quoted\\" \\u00e9"\ndescription = \'\'\'multi\nline\'\'\'\niso_name = "edge-iso"\n'
          'iso_label = "EDGE"\niso_version = "2027.01.02"\nlive_user = "user@@LIVE_USER@@"\nhostname = "host-\u00e9"\n'
          'locale = "es_ES.UTF-8"\ntimezone = "Europe/Madrid"\ncow_spacesize = "1G"\nboot_timeout = -5\n'
          'source = "~/nonexistent-source"\nbadged_binary = "../ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu"\n'
          'packages = [\n  "base",   # comment\n  "linux", "linux", \'nano\',\n  "pkg-\u00e9",\n]\n')
    bad = '../ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu'
    wtext(P / "minimal.toml", f'packages = "only"\nboot_timeout = "7"\nname = 5\niso_version = 20270101\nbadged_binary = "{bad}"\n')
    wtext(P / "bad_toml.toml", 'name = "x\nname = "y\n')
    wtext(P / "bad_type.toml", 'packages = 5\n')
    wtext(P / "bad_int.toml", 'boot_timeout = "x"\n')
    wtext(P / "bad_int2.toml", 'boot_timeout = [1]\n')
    wtext(P / "no_machine.toml", 'machines = ["ghost"]\n')
    wtext(P / "bad_machines.toml", 'machines = 5\n')
    wtext(P / "nobadged.toml", 'machines = ["lenovo"]\nbadged_binary = "../ownAurRepos/none"\niso_version = "1"\n')
    wtext(P / "falsy.toml", 'name = ""\nhostname = 0\nlocale = false\nmachines = ["lenovo"]\nboot_timeout = 3.9\n'
          'description = "d"\nsource = ""\n')
    # an empty repository (no machines) for the "profile has no machines" error
    wtext(w / "repo_empty/profiles/p.toml", f'badged_binary = "{(w / "ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu")}"\n'
          'iso_version = "1"\n')
    (w / "repo_empty/profiles/machines").mkdir(parents=True)
    return w


def variant_source(w: Path, name: str, mutate) -> Path:
    d = w / name
    if not d.exists():
        copytree(w / "14ARP10", d)
        mutate(d)
    return d


def build_iso_trees(w: Path) -> None:
    sq = w / "squash_ok"
    wtext(sq / "etc/passwd", "root:x:0:0::/root:/bin/bash\nlive:x:1000:1000::/home/live:/bin/bash\n")
    wtext(sq / "etc/shadow", "root:!::0:::::\n", 0o400)
    wtext(sq / "etc/sudoers.d/10-live", "live ALL=(ALL) NOPASSWD: ALL\n", 0o440)
    wtext(sq / "usr/bin/badged", "b", 0o755)
    wtext(sq / "usr/local/bin/minerva-session", "s", 0o755)
    for m in ("lenovo", "acer"):
        wtext(sq / f"etc/minerva/sway/{m}.conf", "x")
    wtext(sq / "home/live/.bash_profile", "x")
    wtext(sq / "home/live/.config/waybar/clock-iso", "x", 0o755)
    wtext(sq / "home/live/.config/fcitx5/start.bash", "x", 0o755)
    wtext(sq / "home/live/.mozilla/firefox/minerva.default/user.js", "x")
    wtext(sq / "etc/pacman.conf", "x")
    (sq / "etc/systemd/system/multi-user.target.wants").mkdir(parents=True)
    os.symlink("/usr/lib/systemd/system/NetworkManager.service", sq / "etc/systemd/system/multi-user.target.wants/NetworkManager.service")
    (sq / "etc/systemd/user/sockets.target.wants").mkdir(parents=True)
    os.symlink("/usr/lib/systemd/user/pipewire.socket", sq / "etc/systemd/user/sockets.target.wants/pipewire.socket")
    # a broken one
    bq = w / "squash_bad"
    copytree(sq, bq)
    (bq / "etc/sudoers.d/10-live").chmod(0o644)
    (bq / "usr/bin/badged").chmod(0o700)
    wtext(bq / "etc/pacman.d/hooks/99-minerva-cleanup.hook", "h")
    wtext(bq / "etc/pacman.d/hooks/10-x.hook", "h")
    (bq / "etc/minerva/sway/acer.conf").unlink()
    wtext(bq / "etc/passwd", "root:x:0:0\n")
    wtext(bq / "etc/shadow", "root:x::0\n", 0o400)
    (bq / "home/live/.bash_profile").unlink()
    iso = w / "iso_ok"
    wtext(iso / "arch/x86_64/airootfs.sfs", "SFS")
    wtext(iso / "loader/loader.conf", "timeout 0\n")
    wtext(iso / "loader/entries/10-lenovo.conf", "options minerva.machine=lenovo\n")
    wtext(iso / "loader/entries/20-acer.conf", "options minerva.machine=acer\n")
    wtext(iso / "EFI/BOOT/BOOTx64.EFI", "EFI")
    wtext(iso / "arch/boot/x86_64/vmlinuz-linux", "k")
    wtext(iso / "arch/boot/x86_64/initramfs-linux.img", "i")
    bad = w / "iso_bad"
    copytree(iso, bad)
    wtext(bad / "loader/entries/30-none.conf", "options nothing\n")
    (bad / "arch/boot/x86_64/vmlinuz-linux").unlink()
    wtext(w / "some.iso", "ISO-CONTENT")


# ------------------------------------------------------------------------------------------ fakes
class Fake:
    """The scripted world of the Python side. Mirrors ScriptedRunner of tools/aic_scenario.cc."""

    def __init__(self, spec):
        self.spec = spec
        self.commands = []

    def record(self, argv, env, capture):
        rec = {"argv": [str(a) for a in argv], "env": None, "capture": bool(capture)}
        if env is not None:
            rec["env"] = {k: env.get(k) for k in ("PATH", "LD_LIBRARY_PATH", "LC_ALL")}
        self.commands.append(rec)

    def respond(self, argv, env):
        s = self.spec
        argv = [str(a) for a in argv]
        name = argv[0].rsplit("/", 1)[-1]
        if name == "cc":
            mode = s.get("cc", "missing")
            if mode == "missing":
                raise FileNotFoundError(2, os.strerror(2), argv[0])
            if mode == "fail":
                return 1, "", ""
            Path(argv[5]).write_bytes(b"CC-OUTPUT\n" + Path(argv[6]).read_bytes())
            return 0, "", ""
        if argv[0] == "git":
            mode = s.get("git", "none")
            if mode == "none":
                raise FileNotFoundError(2, os.strerror(2), argv[0])
            if mode == "fail":
                return 128, "", ""
            a = argv[3]
            if a == "rev-parse" and argv[4] == "HEAD":
                return 0, "0123abcdef\n", ""
            if a == "rev-parse" and argv[4] == "--abbrev-ref":
                return 0, "main\n", ""
            if a == "status":
                return 0, ("" if mode == "clean" else " M sway/base.conf\n?? streamer/\n\n"), ""
            if a == "rev-parse" and argv[4] == "--show-toplevel":
                return 0, "/fake/top\n", ""
            return 0, "", ""
        if name == "bash" and len(argv) == 3 and argv[1] == "-n":
            try:
                text = Path(argv[2]).read_bytes()
            except OSError:
                return 1, "", "cannot read\n"
            if b"SYNTAXERR" in text:
                return 2, "", f"{argv[2]}: line 1: syntax error\n"
            return 0, "", ""
        if name == "sway" and len(argv) == 4:
            if b"SWAYERR" in Path(argv[3]).read_bytes():
                return 1, "ignored\n", "bad config\n"
            return 0, "", ""
        if name == "unshare":
            return s.get("unshare_rc", 0), "", ""
        if len(argv) == 2 and argv[1] == "--version":
            if name == "mkarchiso":
                return 0, "mkarchiso 99.1\nsecond line\n", ""
            if name == "xorriso":
                return 0, "", "xorriso 1.5.6 : RockRidge filesystem manipulator\nmore\n"
            if name == "mksquashfs":
                return 0, "mksquashfs version 4.6.1 (2023/03/25)\n", ""
        if name == "xorriso" and len(argv) == 8 and argv[1] == "-osirrox":
            rc = s.get("xorriso_rc", 0)
            if rc:
                return rc, "", " xorriso failed \n"
            frm = Path(s["iso_tree"]) / argv[6][1:]
            if frm.is_dir():
                copytree(frm, argv[7])
            elif frm.exists():
                shutil.copy2(frm, argv[7])
            return 0, "", ""
        if name == "unsquashfs" and len(argv) == 5 and argv[1] == "-no-xattrs":
            rc = s.get("unsquashfs_rc", 0)
            if rc:
                return rc, "", "unsquashfs failed\n"
            copytree(s["squash_tree"], argv[3])
            return 0, "", ""
        if name == "lsblk":
            out = Path(s["lsblk"]).read_text() if s.get("lsblk") else ""
            return s.get("lsblk_rc", 0), out, ""
        if name in ("dd", "sudo"):
            return s.get("dd_rc", 0), "", ""
        if name == "sync":
            return s.get("sync_rc", 0), "", ""
        raise FileNotFoundError(2, os.strerror(2), argv[0])

    def run(self, argv, *, cwd=None, env=None, text=False, capture_output=False, check=False, **kw):
        self.record(argv, env, capture_output)
        rc, out, err = self.respond(argv, env)
        if check and rc != 0:
            raise subprocess.CalledProcessError(rc, argv, out, err)
        return subprocess.CompletedProcess(argv, rc, out, err)

    def popen(self, argv, env=None, stdout=None, stderr=None, text=False, bufsize=-1, **kw):
        argv = [str(a) for a in argv]
        self.record(argv, env, True)
        if argv[0].rsplit("/", 1)[-1] != "mkarchiso":
            raise FileNotFoundError(2, os.strerror(2), argv[0])
        s = self.spec
        if s.get("mk_iso"):
            out = Path(argv[5])
            out.mkdir(parents=True, exist_ok=True)
            (out / s["mk_iso"]).write_bytes(b"FAKE-ISO-BYTES\n")
        data = s.get("mk_output", "").encode("utf-8")
        rc = s.get("mkarchiso_rc", 0)

        class P:
            stdout = io.TextIOWrapper(io.BytesIO(data), encoding="utf-8")

            def wait(self_inner):
                return rc

        return P()


class FakeDT(__import__("datetime").datetime):
    @classmethod
    def now(cls, tz=None):
        return cls(*CLOCK)


def tz_name(offset: int) -> str:
    if offset == 0:
        return "UTC"
    hours = abs(offset) // 3600
    return f"Etc/GMT{'-' if offset > 0 else '+'}{hours}"


@contextlib.contextmanager
def patched(spec, fake):
    saved_env = dict(os.environ)
    saved = {}

    def patch(obj, attr, value):
        saved[(id(obj), attr)] = (obj, attr, getattr(obj, attr))
        setattr(obj, attr, value)

    os.environ.clear()
    os.environ.update(spec.get("env", {}))
    os.environ["TZ"] = tz_name(spec.get("tz_offset", 0))
    time.tzset()
    tools = set(spec.get("tools", []))
    patch(shutil, "which", lambda cmd, mode=os.F_OK | os.X_OK, path=None: ("/fake/bin/" + cmd) if cmd in tools else None)
    patch(subprocess, "run", fake.run)
    patch(subprocess, "Popen", fake.popen)
    patch(os, "geteuid", lambda: spec.get("euid", 1000))
    free = spec.get("free_bytes", 50 << 30)
    patch(build, "free_bytes", lambda p: free)
    patch(checks, "free_bytes", lambda p: free)
    for mod in (render, build, verify):
        patch(mod, "datetime", FakeDT)
    answers = io.StringIO(spec.get("stdin", ""))

    def fake_input(prompt=""):
        sys.stdout.write(prompt)
        sys.stdout.flush()
        line = answers.readline()
        if line == "":
            raise EOFError("EOF when reading a line")
        return line.rstrip("\n")

    usb.input = fake_input  # shadows the builtin inside the module
    block = spec.get("block", False)
    patch(usb, "stat", type("S", (), {"S_ISBLK": staticmethod(lambda mode: block)}))
    try:
        yield
    finally:
        for obj, attr, value in saved.values():
            setattr(obj, attr, value)
        del usb.input
        os.environ.clear()
        os.environ.update(saved_env)
        time.tzset()


# ------------------------------------------------------------------------------------------ ops (Python)
def profile_json(p):
    def machine(m):
        return {"name": m.name, "title": m.title, "dmi": list(m.dmi), "sway_source": m.sway_source,
                "packages": list(m.packages), "kernel_params": list(m.kernel_params),
                "boot_order": m.boot_order, "cmdline_param": m.cmdline_param}
    return {
        "name": p.name, "description": p.description, "iso_name": p.iso_name, "iso_label": p.iso_label,
        "iso_publisher": p.iso_publisher, "iso_application": p.iso_application, "iso_version": p.iso_version,
        "live_user": p.live_user, "hostname": p.hostname, "locale": p.locale, "timezone": p.timezone,
        "cow_spacesize": p.cow_spacesize, "boot_timeout": p.boot_timeout, "packages": list(p.packages),
        "machines": [machine(m) for m in p.machines], "source_dir": str(p.source_dir),
        "repo_root": str(p.repo_root), "profile_file": str(p.profile_file),
        "badged_binary": str(p.badged_binary) if p.badged_binary else None,
        "machine_packages": {k: list(v) for k, v in p.machine_packages.items()},
        "all_packages": list(p.all_packages),
    }


def py_op(spec):
    op = spec["op"]

    def load():
        return profiles.load_profile(Path(spec["profile"]), spec.get("source"))

    if op == "profile":
        return profile_json(load())
    if op == "list":
        root = Path(spec["root"])
        return {"profiles": [str(p) for p in profiles.list_profiles(root)], "machines": profiles.available_machines(root)}
    if op == "find_profile":
        return str(profiles.find_profile(Path(spec["root"]), spec["name"]))
    if op == "render":
        p = load()
        render.ASSETS = Path(spec["assets"]) if spec.get("assets") else p.repo_root / "assets"
        Path(spec["build"]).mkdir(parents=True, exist_ok=True)
        pd = render.render(p, Path(spec["build"]), Path(spec["share"]))
        return {"profile_dir": str(pd)}
    if op == "validate":
        notes, errors = checks.validate_rendered(load(), Path(spec["profile_dir"]))
        # The reference lists leaked files in directory order (rglob); the C++ core sorts them.
        leaks = sorted(e for e in errors if e.startswith("secret leaked into rendered file: "))
        errors = [e for e in errors if not e.startswith("secret leaked into rendered file: ")] + leaks
        return {"notes": notes, "errors": errors}
    if op == "doctor":
        ok, notes = checks.doctor(Path(spec["root"]), load(), spec.get("toolchain"))
        return {"ok": ok, "notes": notes}
    if op == "toolchain":
        root = build.find_toolchain(Path(spec["root"]), spec.get("toolchain"))
        env = build.toolchain_env(root)
        return {"root": str(root), "env": dict(sorted(env.items())), "share": str(build.toolchain_share(root)),
                "versions": build.toolchain_version(root, env)}
    if op == "build":
        iso = build.build_iso(load(), Path(spec["profile_dir"]), Path(spec["build"]), Path(spec["out"]), Path(spec["toolchain"]))
        return {"iso": str(iso)}
    if op == "free_space":
        build.check_free_space(Path(spec["build"]), Path(spec["out"]))
        return "enough"
    if op == "verify":
        notes, errors, d = verify.verify_iso(Path(spec["iso"]), Path(spec["dir"]), spec.get("toolchain"),
                                             Path(spec["root"]) if spec.get("root") else None)
        # The reference lists the hooks in directory order (glob); the C++ core sorts them.
        import ast
        prefix = "build-only pacman hooks still present: "
        errors = [prefix + repr(sorted(ast.literal_eval(e[len(prefix):]))) if e.startswith(prefix) else e for e in errors]
        return {"notes": notes, "errors": errors, "dir": str(d)}
    if op == "usb_list":
        return usb.print_usb_disks()
    if op == "burn":
        return usb.burn(Path(spec["iso"]), Path(spec["device"]), yes=spec.get("yes", False))
    if op == "json":
        return json.loads(Path(spec["file"]).read_bytes().decode("utf-8"))
    if op == "jsonc":
        return {"stripped": util.strip_jsonc(Path(spec["file"]).read_bytes().decode("utf-8"))}
    if op == "toml":
        return tomllib.loads(Path(spec["file"]).read_bytes().decode("utf-8"))
    if op == "util":
        return {"human": [util.human_size(n) for n in spec["sizes"]], "sha256": util.sha256_file(Path(spec["file"])),
                "dedupe": util.dedupe(["b", "a", "b", "c", "a"]),
                "sway": render._patch_sway_idle(Path(spec["sway_file"]).read_text(encoding="utf-8")) if spec.get("sway_file") else None}
    raise ValueError(f"unknown scenario op {op}")


def transcript(out, err, commands, result):
    cmds = "".join(json.dumps(c) + "\n" for c in commands)
    return f"== stdout\n{out}== stderr\n{err}== commands\n{cmds}== result\n{result}\n"


def run_python(spec) -> str:
    fake = Fake(spec)
    out, err = io.StringIO(), io.StringIO()
    with patched(spec, fake), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            result = json.dumps(py_op(spec), indent=2, default=str)
        except Exception as exc:  # noqa: BLE001 - the transcript records every failure
            name = type(exc).__name__
            result = f"ERROR {name}" if name in MSG_CLASSES_NO_TEXT else f"ERROR {name}: {exc}"
    return transcript(out.getvalue(), err.getvalue(), fake.commands, result)


def run_cpp(spec, spec_path: Path) -> str:
    spec = dict(spec)
    spec["env"] = {**spec.get("env", {}), "TZ": tz_name(spec.get("tz_offset", 0))}  # the oracle process has it too
    spec_path.write_text(json.dumps(spec))
    proc = subprocess.run([SCENARIO, str(spec_path)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        return f"CPP-FAILED rc={proc.returncode}\n{proc.stdout}\n{proc.stderr}"
    return proc.stdout


# ------------------------------------------------------------------------------------------ trees
def dump_tree(root: Path):
    out = {}
    root = Path(root)
    if not root.exists() and not root.is_symlink():
        return out
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for name in dirnames + filenames:
            p = Path(dirpath) / name
            rel = str(p.relative_to(root))
            st = p.lstat()
            if stat.S_ISLNK(st.st_mode):
                out[rel] = ("link", os.readlink(p))
            elif stat.S_ISDIR(st.st_mode):
                out[rel] = ("dir", stat.S_IMODE(st.st_mode))
            else:
                out[rel] = ("file", stat.S_IMODE(st.st_mode), hashlib.sha256(p.read_bytes()).hexdigest(), st.st_size)
    return out


def tree_diff(a, b, label, a_root=None, b_root=None):
    msgs = []
    for k in sorted(set(a) | set(b)):
        if k not in a:
            msgs.append(f"{label}: only in C++: {k}")
        elif k not in b:
            msgs.append(f"{label}: only in Python: {k}")
        elif a[k] != b[k]:
            msgs.append(f"{label}: differs: {k}\n    python: {a[k]}\n    c++:    {b[k]}")
    return msgs


# ------------------------------------------------------------------------------------------ scenarios
class Runner:
    def __init__(self, base: Path):
        self.base = base
        self.w = build_world(base)
        build_iso_trees(self.w)
        self.failures = 0
        self.count = 0
        self.specdir = base / "specs"
        self.specdir.mkdir(parents=True, exist_ok=True)
        self.keep_checks = []  # (name, ok)
        self.env_default = {"HOME": str(self.w / "home"), "PATH": "/fake/usr/bin:/fake/bin"}
        (self.w / "home").mkdir(exist_ok=True)
        self.tools_all = ["mkarchiso", "xorriso", "mksquashfs", "mkfs.fat", "mcopy", "mmd", "pacman", "pacstrap",
                          "arch-chroot", "unshare", "unsquashfs", "lsblk", "qemu-system-x86_64"]

    def spec(self, op, **kw):
        s = {"op": op, "env": dict(self.env_default), "tools": [], "git": "none", "cc": "missing"}
        s.update(kw)
        return s

    def scenario(self, name, spec, trees=(), prepare=None, expect=None, cleanup=()):
        """Run the Python reference and the C++ tool; compare transcript and trees."""
        self.count += 1
        spec_path = self.specdir / f"{self.count:03d}.json"
        results = []
        for who in ("python", "cpp"):
            for t in list(trees) + list(cleanup):
                t = Path(t)
                if t.is_symlink() or t.is_file():
                    t.unlink()
                elif t.exists():
                    shutil.rmtree(t)
            if prepare:
                prepare()
            text = run_python(spec) if who == "python" else run_cpp(spec, spec_path)
            dumps = {str(t): dump_tree(Path(t)) for t in trees}
            results.append((text, dumps))
        (pt, pd), (ct, cd) = results
        problems = []
        if pt != ct:
            import difflib
            problems.append("transcripts differ:\n" + "".join(difflib.unified_diff(
                pt.splitlines(True), ct.splitlines(True), "python", "c++", n=2)))
        for t in pd:
            problems += tree_diff(pd[t], cd[t], t)
        if expect is not None:
            for needle in ([expect] if isinstance(expect, str) else expect):
                if needle not in pt:
                    problems.append(f"expected text missing in the Python transcript: {needle!r}")
        if problems:
            self.failures += 1
            print(f"[FAIL] {name}")
            for p in problems[:12]:
                print("   " + p.replace("\n", "\n   "))
        else:
            print(f"[ ok ] {name}")
        for t in list(trees) + list(cleanup):
            t = Path(t)
            if t.is_symlink() or t.is_file():
                t.unlink()
            elif t.exists():
                shutil.rmtree(t)
        return pt


def _documented_difference(self, name, spec):
    """The oracle accepts the input, the C++ reader refuses it with a clear error (documented in ESSENCE.tex)."""
    self.count += 1
    spec_path = self.specdir / f"{self.count:03d}.json"
    py = run_python(spec)
    cpp = run_cpp(spec, spec_path)
    if "== result\nERROR " not in py and "== result\nERROR TOMLDecodeError" in cpp:
        print(f"[ ok ] {name} (documented difference: refused by the C++ reader)")
    else:
        self.failures += 1
        print(f"[FAIL] {name}\n   python: {py!r}\n   c++: {cpp!r}")


Runner.documented_difference = _documented_difference


def main() -> int:
    if not SCENARIO or not Path(SCENARIO).exists():
        print("AIC_SCENARIO (the aic_scenario binary) is required", file=sys.stderr)
        return 2
    TMP.mkdir(parents=True, exist_ok=True)
    base = Path(TMP)
    r = Runner(base)
    import scenarios  # noqa: E402  (same folder, loaded below)
    scenarios.run_all(r)
    print(f"{r.count} scenarios, {r.failures} failed")
    shutil.rmtree(base / "world", ignore_errors=True)
    return 0 if r.failures == 0 and r.count > 0 else 1


if __name__ == "__main__":
    sys.path.insert(0, str(HERE))
    raise SystemExit(main())
