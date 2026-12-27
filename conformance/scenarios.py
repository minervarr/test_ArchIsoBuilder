# SPDX-License-Identifier: AGPL-3.0-or-later
"""The scenario list of the conformance suite (see conformance.py)."""
from __future__ import annotations

import json
import os
import shutil
import time
from pathlib import Path


def write(path: Path, data, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode("utf-8"))
    path.chmod(mode)
    return path


JSON_CASES = [
    "", " ", "{", '{"a"', '{"a":', '{"a":1', '{"a":1,}', '{"a":1,', '{,}', "[", "[1", "[1,]", "[1,", "[,]", "[1 2]",
    '{"a" 1}', '{"a":1 "b":2}', '"abc', '"a\nb"', '"\\x"', '"\\u12"', '"\\u12zz"', '"\\ud800"', "01", "1.", "-", "-x",
    "nul", "NaN", "-Infinity", "Infinity", "1e", "1e5", "1E+5", "[1,2]x", "\ufeff1", "tru", '{"a":1}}', '"\\', "{1:2}",
    "[1,]x", '{"a":1,  }', '"\\ud83d\\ude00"', '"\\ud83d\\u12"', '{"a" : }', "[ ]", "{ }", "1 2", '"\t"',
    '{"b": [1, 2.5, true, null, "x"], "a": {"k": {}}, "e": []}', '{"a":1,"a":2,"b":3}', "-0", "0", "123456789012345678901234567890",
    "1e400", "-1e400", "0.1", "100.0", "1e16", "1e15", "0.0001", "0.00001", "1.5e-7", "123456789.123456789", "-0.0",
    '"\u00e9\u4e2d\U0001f600"', '"\\u00e9\\u4e2d\\ud83d\\ude00"', '"\\u007f\\u0000\\u001f"', '"a\\/b\\b\\f\\n\\r\\t\\"\\\\"',
    '\n\n  {"a":\n   [1,\n   x]}', '{"é": "ü", "中": 1}', '  [1 , 2 ,3 ]  \n', '[[[[[[[[[[1]]]]]]]]]]', '{"a":{"b":{"c":[{"d":null}]}}}',
    'true', 'false', 'null', '"x"', '12', 'tr ue', '[1}', '{"a":1]', "'single'", '{"a":"\\ud800\\u0041"}', '"\\ude00"',
    '["\\ud83d", "\\ud83dx", "\\ud83d\\n"]', '{"k":\t1,\r"j"\n:2}', "9" * 30 + ".5", "-" + "9" * 5,
]

JSONC_CASES = [
    '{"a": "x // y", /* c */ "b": 1 // t\n}',
    '/* unterminated',
    '"unterminated string // x',
    '"esc \\" // still string" // real comment\n',
    '// only comment',
    'a/b /* x */ c // d\ne',
    '"\\',
    '"abc\\',
    '/**/x//',
    '"a" "b"',
]

TOML_OK = [
    'a = 1\nb = "x"\n',
    '# comment\nname = "x\\ty\\u00e9\\U0001F600"  # tail\nn = 0x10\nm = 0o17\nb = 0b101\nlist = [\n  "a", # one\n  \'b\',\n]\nflag = true\nno = false\n',
    'ml = """\nline1\nline2\\\n   joined"""\nlit = \'\'\'\nraw \\n text\n\'\'\'\n',
    'big = 1_000_000\nneg = -5\npos = +7\nf = 1.5\ne = 1e3\nz = 0\n',
    'quoted-key = 1\n"with space" = 2\n\'lit key\' = 3\nbare_key-1 = 4\n',
    'nested = [[1, 2], ["a", [true]]]\nempty = []\n',
    'crlf = "a"\r\nb = 2\r\n',
    's = "a \\"quoted\\" \\\\ b"\nl = \'C:\\path\'\n',
    'ml2 = """a ""quote"" b"""\nml3 = """x"""""\n',
    '',
    '\n\n# only comments\n',
    'arr = [ 1, 2,\n 3 ,\n]\n',
]

TOML_BAD = [
    'a = \n', 'a = 1 b = 2\n', 'a = 1\na = 2\n', '= 1\n', 'a = "unterminated\n', 'a = [1, 2\n', 'a = 01\n',
    'a = 1__0\n', 'a = "\\q"\n', 'a = "\\uD800"\n', 'a = tru\n',
]
TOML_UNSUPPORTED = ['[table]\nx = 1\n', 'a.b = 1\n', 'a = {b = 1}\n', 'd = 1979-05-27\n', 't = 07:32:00\n']


def run_all(r):
    w = r.w
    S = r.spec
    repo = w / "src_ArchIsoBuilder"
    src = w / "14ARP10"
    share = w / "toolchain/usr/share/archiso"
    videos = repo / "profiles/videos.toml"

    # ------------------------------------------------------------ profiles
    r.scenario("profile videos (source override)", S("profile", profile=str(videos), source=str(src)), expect='"iso_name": "minerva-live"')
    r.scenario("profile videos (env MINERVA_SOURCE)", S("profile", profile=str(videos), env={**r.env_default, "MINERVA_SOURCE": "~/envsrc"}))
    r.scenario("profile videos (default source from the profile, ~ expanded)", S("profile", profile=str(videos)))
    r.scenario("profile videos (empty override falls through)", S("profile", profile=str(videos), source=""))
    for name in ("edge", "minimal", "falsy", "nobadged", "bad_toml", "bad_type", "bad_int", "bad_int2", "no_machine", "bad_machines"):
        r.scenario(f"profile {name}", S("profile", profile=str(repo / f"profiles/{name}.toml"), source=str(src)))
    r.scenario("profile missing file", S("profile", profile=str(repo / "profiles/ghost.toml")))
    r.scenario("profile via relative symlink path", S("profile", profile=str(repo / "profiles/../profiles/./videos.toml"), source=str(src) + "//"))
    r.scenario("list profiles and machines", S("list", root=str(repo)))
    r.scenario("list in an empty repo", S("list", root=str(w / "repo_empty")))
    r.scenario("find_profile videos", S("find_profile", root=str(repo), name="videos"))
    r.scenario("find_profile missing", S("find_profile", root=str(repo), name="nope"))

    # ------------------------------------------------------------ render
    def rspec(profile="videos", source=None, build="b", cc="missing", git="none", share_=share / "../archiso", **kw):
        return S("render", profile=str(repo / f"profiles/{profile}.toml"), source=str(source or src),
                 build=str(w / build), share=str(share_), cc=cc, git=git, **kw)

    bt = lambda b: [w / b]  # noqa: E731
    r.scenario("render videos, no compiler, no git (prebuilt clock, empty git info)", rspec(build="r1"), trees=bt("r1"), expect='"profile_dir"')
    r.scenario("render videos, compiler works, dirty git", rspec(build="r2", cc="ok", git="ok"), trees=bt("r2"), expect='"profile_dir"')
    r.scenario("render videos, compiler fails (rc 1) -> prebuilt", rspec(build="r3", cc="fail", git="clean"), trees=bt("r3"))
    r.scenario("render videos, git fails", rspec(build="r3b", git="fail"), trees=bt("r3b"))
    r.scenario("render videos, iso_version auto, clock +01:00", rspec(build="r4", tz_offset=3600), trees=bt("r4"), expect='"profile_dir"')
    r.scenario("render videos, clock -05:00", rspec(build="r4b", tz_offset=-18000, git="ok"), trees=bt("r4b"))
    r.scenario("render edge (glob machines, unusual values)", rspec("edge", build="r5", cc="ok"), trees=bt("r5"), expect='"profile_dir"')
    r.scenario("render minimal (numeric iso_version, string packages)", rspec("minimal", build="r6"), trees=bt("r6"))
    r.scenario("render falsy values fall back to defaults", rspec("falsy", build="r6b"), trees=bt("r6b"))
    r.scenario("render with an explicit assets folder", rspec(build="r6c", assets=str(repo / "assets")), trees=bt("r6c"))

    nop = lambda d: (d / "waybar/clock-iso").unlink()  # noqa: E731
    from conformance import variant_source  # noqa
    s_noprebuilt = variant_source(w, "src_noprebuilt", nop)
    r.scenario("render: no compiler and no prebuilt binary", rspec(source=s_noprebuilt, build="r7"), trees=bt("r7"))
    r.scenario("render: compiler fails and no prebuilt binary", rspec(source=s_noprebuilt, build="r7b", cc="fail"), trees=bt("r7b"))
    r.scenario("render: compiler works without prebuilt binary", rspec(source=s_noprebuilt, build="r7c", cc="ok"), trees=bt("r7c"))
    s_nofoot = variant_source(w, "src_nofoot", lambda d: (d / "foot/foot.ini").unlink())
    r.scenario("render: allowlisted source file missing", rspec(source=s_nofoot, build="r8"), trees=bt("r8"))
    s_nodir = w / "src_does_not_exist"
    r.scenario("render: source directory missing", rspec(source=s_nodir, build="r8b"), trees=bt("r8b"))
    s_nomark = variant_source(w, "src_nomarkers", lambda d: write(d / "sway/base.conf", "no markers\n"))
    r.scenario("render: sway base without markers", rspec(source=s_nomark, build="r9"), trees=bt("r9"))
    s_inline = variant_source(w, "src_inlinemarker", lambda d: write(d / "sway/base.conf", "x # >>> machine-specific\n# <<< machine-specific\n"))
    r.scenario("render: marker only inside a line (quirk: list.index fails)", rspec(source=s_inline, build="r9b"), trees=bt("r9b"))
    s_swap = variant_source(w, "src_swapped", lambda d: write(d / "sway/base.conf", "a\n# <<< machine-specific\nb\n# >>> machine-specific\nc\nexec swayidle x\nd\n"))
    r.scenario("render: end marker before begin marker", rspec(source=s_swap, build="r9c"), trees=bt("r9c"))
    s_json = variant_source(w, "src_badjson", lambda d: write(d / "waybar/config.jsonc", '{ "a": 1, }'))
    r.scenario("render: waybar config is not valid JSON", rspec(source=s_json, build="r10"), trees=bt("r10"))
    s_nl = variant_source(w, "src_crlf", lambda d: (write(d / "waybar/config.jsonc", b'{\r\n "a": "pwvucontrol",\r\n // c\r\n "b": 1}\r\n'),
                                                  write(d / "sway/base.conf", b"a\r\n# >>> machine-specific\r\nx\r\n# <<< machine-specific\r\nexec swayidle \\\r\n  y\r\nz\r\n"),
                                                  write(d / "foot/foot.ini", b"binary\xff\xfe\r\ndata\r\n")))
    r.scenario("render: CRLF everywhere, non-UTF-8 bytes in a copied file", rspec(source=s_nl, build="r11"), trees=bt("r11"))
    s_badutf = variant_source(w, "src_badutf", lambda d: write(d / "waybar/config.jsonc", b'{"a": "\xff"}'))
    r.scenario("render: invalid UTF-8 in a patched file", rspec(source=s_badutf, build="r11b"), trees=bt("r11b"))
    r.scenario("render: no badged binary", rspec("nobadged", build="r12"), trees=bt("r12"))
    r.scenario("render: baseline missing", rspec(build="r13", share_=w / "no-share"), trees=bt("r13"))
    r.scenario("render: profile without machines", S("render", profile=str(w / "repo_empty/profiles/p.toml"), source=str(src), build=str(w / "r14"),
                                                      share=str(share), assets=str(repo / "assets")), trees=bt("r14"))
    r.scenario("render: broken profile", rspec("bad_toml", build="r15"), trees=bt("r15"))
    # assets variations: CRLF in an asset, missing asset
    assets2 = w / "assets_crlf"
    shutil.copytree(repo / "assets", assets2, symlinks=True)
    write(assets2 / "live/motd", b"line1\r\nline2\rline3\n")
    write(assets2 / "live/minerva-create-user", b"#!/bin/bash\r\nuser=@@LIVE_USER@@\r\n")
    r.scenario("render: CRLF in assets is normalised", rspec(build="r16", assets=str(assets2)), trees=bt("r16"))
    assets3 = w / "assets_nomotd"
    shutil.copytree(repo / "assets", assets3, symlinks=True)
    (assets3 / "live/motd").unlink()
    r.scenario("render: missing asset", rspec(build="r17", assets=str(assets3)), trees=bt("r17"))
    assets4 = w / "assets_nohooks"
    shutil.copytree(repo / "assets", assets4, symlinks=True)
    shutil.rmtree(assets4 / "live/pacman-hooks")
    r.scenario("render: no pacman hooks folder", rspec(build="r18", assets=str(assets4)), trees=bt("r18"))

    # ------------------------------------------------------------ validate (on a rendered tree)
    import conformance as C
    base_build = w / "vbase"
    base_build.mkdir()
    spec0 = rspec(build="vbase", cc="ok", git="ok")
    C.run_python(spec0)  # renders with the oracle
    rendered = base_build / "profile"

    def vcopy(name, mutate=None):
        d = w / name
        if d.exists():
            shutil.rmtree(d)
        shutil.copytree(rendered, d, symlinks=True)
        if mutate:
            mutate(d)
        return d

    def vspec(d, tools=(), source=None, **kw):
        return S("validate", profile=str(videos), source=str(source or src), profile_dir=str(d), tools=list(tools), **kw)

    r.scenario("validate: clean tree", vspec(vcopy("v1")), expect='"ok    waybar JSON"')
    r.scenario("validate: sway installed", vspec(vcopy("v2"), tools=["sway"]))

    def m3(d):
        write(d / "airootfs/usr/local/bin/minerva-session", "SYNTAXERR\n")
        write(d / "profiledef.sh", "SYNTAXERR\n")
        (d / "airootfs/etc/skel/.bashrc").unlink()
        write(d / "airootfs/etc/minerva/sway/lenovo.conf", "SWAYERR\n")
        (d / "airootfs/etc/minerva/sway/acer.conf").unlink()
    r.scenario("validate: bash errors, missing script, sway error, missing sway conf", vspec(vcopy("v3", m3), tools=["sway"]))

    def m4(d):
        write(d / "airootfs/etc/skel/.config/waybar/config.jsonc", '{"a": 1,}')
    r.scenario("validate: invalid waybar JSON", vspec(vcopy("v4", m4)))
    r.scenario("validate: missing waybar file", vspec(vcopy("v4b", lambda d: (d / "airootfs/etc/skel/.config/waybar/config.jsonc").unlink())))

    def m5(d):
        write(d / "airootfs/etc/skel/.bashrc", "echo FAKE-TOKEN-0123456789\n")
        write(d / "airootfs/etc/zz-secret", "x FAKE-APP-SECRET y")
        os.symlink("airootfs/etc/zz-secret", d / "zz-link")
        write(d / "airootfs/etc/bin-ok", b"\xff\xfe nothing here \xff")
    r.scenario("validate: streamer secrets leaked into the image", vspec(vcopy("v5", m5)))
    s_nostreamer = C.variant_source(w, "src_nostreamer", lambda d: shutil.rmtree(d / "streamer"))
    r.scenario("validate: no streamer folder in the source", vspec(vcopy("v6"), source=s_nostreamer))
    s_cfg = C.variant_source(w, "src_nostreamercfg", lambda d: (d / "streamer/config.toml").unlink())
    r.scenario("validate: streamer folder without config.toml", vspec(vcopy("v7"), source=s_cfg))
    s_nosecret = C.variant_source(w, "src_nosecrets", lambda d: write(d / "streamer/config.toml", "name = 1\n  auth_token = \"x\"\n"))
    r.scenario("validate: config without secrets", vspec(vcopy("v8"), source=s_nosecret))
    s_sec = C.variant_source(w, "src_sec2", lambda d: write(d / "streamer/config.toml",
                             'auth_token\n =\n\n "A1"\napp_secret="A1"\nauth_token = ""\n\tauth_token = "no"\nauth_token="two words"\napp_secret="unterminated\n'))
    r.scenario("validate: secret regex corner cases (line starts, whitespace across lines, repeated, empty)",
               vspec(vcopy("v9", lambda d: write(d / "airootfs/leak", "two words and A1")), source=s_sec))

    # ------------------------------------------------------------ doctor
    tc = str(w / "toolchain")
    full = r.tools_all
    dspec = lambda **kw: S("doctor", profile=str(videos), source=str(src), root=str(repo), toolchain=tc, tools=full, **kw)  # noqa: E731
    r.scenario("doctor: everything present", dspec())
    r.scenario("doctor: unshare fails", dspec(unshare_rc=1))
    r.scenario("doctor: low free space", dspec(free_bytes=5 << 30))
    r.scenario("doctor: tools missing", S("doctor", profile=str(videos), source=str(src), root=str(repo), toolchain=tc, tools=["mkarchiso"]))
    r.scenario("doctor: unshare not installed", S("doctor", profile=str(videos), source=str(src), root=str(repo), toolchain=tc,
                                                  tools=[t for t in full if t != "unshare"]))
    r.scenario("doctor: source and badged missing", S("doctor", profile=str(repo / "profiles/nobadged.toml"), source=str(w / "none"),
                                                      root=str(repo), toolchain=tc, tools=full))
    r.scenario("doctor: rootless toolchain layout", S("doctor", profile=str(videos), source=str(src), root=str(repo), toolchain=str(w / "toolchain_rootless"), tools=full))

    # ------------------------------------------------------------ toolchain
    tspec = lambda **kw: S("toolchain", root=str(repo), toolchain=tc, tools=full, **kw)  # noqa: E731
    r.scenario("toolchain: env with LD paths", tspec())
    r.scenario("toolchain: env keeps LD_LIBRARY_PATH and LC_ALL", tspec(env={**r.env_default, "LD_LIBRARY_PATH": "/x/lib:", "LC_ALL": "es_ES.UTF-8"}))
    r.scenario("toolchain: empty PATH", tspec(env={"HOME": r.env_default["HOME"], "PATH": ""}))
    r.scenario("toolchain: no PATH at all", tspec(env={"HOME": r.env_default["HOME"]}))
    r.scenario("toolchain: ~ override", S("toolchain", root=str(repo), toolchain="~/../world/toolchain", env={"HOME": str(w / "home"), "PATH": "/p"}))

    # ------------------------------------------------------------ build
    prof_dir = base_build / "profile"
    out = w / "out"
    bspec = lambda **kw: S("build", **{"profile": str(videos), "source": str(src), "profile_dir": str(prof_dir), "build": str(base_build),  # noqa: E731
                                       "out": str(out), "toolchain": tc, "tools": full, "mk_iso": "minerva-live-2026.12.26-x86_64.iso", **kw})
    btrees = [out, base_build / "work", base_build / "logs"]
    r.scenario("build: success, CR-progress output", bspec(mk_output="Start\rprogress 10%\rprogress 50%\r\nDone\nlast line without newline\n[mkarchiso] x"), trees=btrees, expect='"iso"')
    r.scenario("build: output without any newline", bspec(mk_output="no newline at all"), trees=btrees)
    r.scenario("build: empty output", bspec(mk_output=""), trees=btrees)
    r.scenario("build: unicode output", bspec(mk_output="caf\u00e9 \u4e2d\u6587 \U0001f600\n" * 3), trees=btrees)
    r.scenario("build: mkarchiso fails", bspec(mk_output="oops\n", mkarchiso_rc=3), trees=btrees)
    r.scenario("build: no ISO produced", bspec(mk_output="ok\n", mk_iso=None), trees=btrees)
    r.scenario("build: mkarchiso not on the toolchain PATH", bspec(tools=[]), trees=btrees)
    r.scenario("build: other toolchain layout", S("build", profile=str(videos), source=str(src), profile_dir=str(prof_dir), build=str(base_build), out=str(out),
                                                  toolchain=str(w / "toolchain_rootless"), tools=full, mk_iso="minerva-live-x-x86_64.iso", mk_output="x\n"), trees=btrees)

    def two_isos():
        out.mkdir(parents=True, exist_ok=True)
        old = write(out / "minerva-live-2000.01.01-x86_64.iso", "OLD")
        os.utime(old, (1000, 1000))
        write(out / "minerva-live-notmatch.iso", "NO")
        write(out / "other-2026-x86_64.iso", "NO")
    r.scenario("build: picks the newest matching ISO", bspec(mk_output="x\n"), trees=btrees, prepare=two_isos)

    def no_manifest():
        two_isos()
    nm_build = w / "bld_nomanifest"

    def nm_prepare():
        (nm_build / "source").mkdir(parents=True, exist_ok=True)
        (nm_build / "source/MANIFEST.json").unlink(missing_ok=True)
    r.scenario("build: no source manifest", S("build", profile=str(videos), source=str(src), profile_dir=str(prof_dir), build=str(nm_build), out=str(out),
                                              toolchain=tc, tools=full, mk_iso="minerva-live-2026.12.26-x86_64.iso", mk_output="y\n"),
               trees=[out, nm_build / "work", nm_build / "logs"], prepare=nm_prepare, cleanup=[nm_build])
    bad_build = w / "bld_badmanifest"

    def bm_prepare():
        write(bad_build / "source/MANIFEST.json", "{not json")
    r.scenario("build: corrupt source manifest", S("build", profile=str(videos), source=str(src), profile_dir=str(prof_dir), build=str(bad_build), out=str(out),
                                                   toolchain=tc, tools=full, mk_iso="minerva-live-2026.12.26-x86_64.iso", mk_output="y\n"),
               trees=[out, bad_build / "work", bad_build / "logs"], prepare=bm_prepare, cleanup=[bad_build])
    r.scenario("free space: enough", S("free_space", build=str(w), out=str(w)))
    r.scenario("free space: low", S("free_space", build=str(w), out=str(w), free_bytes=(12 << 30) - 1))
    r.scenario("free space: exactly the minimum", S("free_space", build=str(w), out=str(w), free_bytes=12 << 30))

    # ------------------------------------------------------------ verify
    vd = w / "vd"
    vtrees = [vd, w / "vd-20261226T123456"]
    vs = lambda **kw: S("verify", **{"iso": str(w / "some.iso"), "dir": str(vd), "toolchain": tc, "root": str(repo), "tools": full,  # noqa: E731
                                     "iso_tree": str(w / "iso_ok"), "squash_tree": str(w / "squash_ok"), **kw})
    r.scenario("verify: healthy ISO", vs(), trees=vtrees, expect='ok    live user entry')
    r.scenario("verify: broken ISO (modes, hooks, missing files, entries)", vs(iso_tree=str(w / "iso_bad"), squash_tree=str(w / "squash_bad")), trees=vtrees)
    r.scenario("verify: ISO file missing", S("verify", iso=str(w / "ghost.iso"), dir=str(vd), toolchain=tc, root=str(repo), tools=full), trees=vtrees)
    r.scenario("verify: no xorriso in PATH", vs(tools=["unsquashfs"]), trees=vtrees)
    r.scenario("verify: no unsquashfs in PATH", vs(tools=["xorriso"]), trees=vtrees)
    r.scenario("verify: xorriso fails", vs(xorriso_rc=5), trees=vtrees)
    r.scenario("verify: unsquashfs fails", vs(unsquashfs_rc=1), trees=vtrees)

    def vd_exists():
        write(vd / "old/marker", "m")
    r.scenario("verify: destination exists -> time-stamped folder", vs(), trees=vtrees, prepare=vd_exists)
    r.scenario("verify: no repo root given (uses the working directory)", S("verify", iso=str(w / "some.iso"), dir=str(vd), toolchain=tc, tools=full,
                                                                              iso_tree=str(w / "iso_ok"), squash_tree=str(w / "squash_ok")), trees=vtrees)
    r.scenario("verify: toolchain not found", S("verify", iso=str(w / "some.iso"), dir=str(vd), toolchain=str(w / "none"), root=str(w / "none2"), tools=full), trees=vtrees)

    # ------------------------------------------------------------ usb
    devfile = write(w / "fakedev", "")
    other = write(w / "otherdev", "")

    def lsblk(name, data):
        return str(write(w / f"lsblk_{name}.json", json.dumps(data)))
    disk = {"name": "sda", "path": str(devfile), "size": "29.7G", "type": "disk", "tran": "usb", "model": "SanDisk ", "serial": "AB1",
            "mountpoints": [None], "children": [{"name": "sda1", "type": "part", "mountpoints": [None]}]}
    sata = {"name": "sdb", "path": "/dev/sdb", "size": "1T", "type": "disk", "tran": "sata", "model": "Big", "mountpoints": ["/"]}
    nomodel = {"name": "sdc", "path": str(other), "size": "8G", "type": "disk", "tran": "usb", "model": None, "serial": None,
               "mountpoints": [None, "/mnt/a", "", "/mnt/b"], "children": [{"mountpoints": ["/mnt/c"], "children": [{"mountpoints": ["/mnt/deep"]}]}]}
    noname = {"type": "disk", "tran": "usb"}
    l_ok = lsblk("ok", {"blockdevices": [disk, sata, nomodel, noname]})
    l_none = lsblk("none", {"blockdevices": [sata]})
    l_empty = lsblk("empty", {})
    l_mounted = lsblk("mounted", {"blockdevices": [{**disk, "children": [{"mountpoints": ["/run/media/u/M"]}]}]})
    r.scenario("usb list: disks, mounts, missing fields", S("usb_list", lsblk=l_ok, tools=["lsblk"]), expect='SanDisk')
    r.scenario("usb list: none", S("usb_list", lsblk=l_none, tools=["lsblk"]))
    r.scenario("usb list: no blockdevices key", S("usb_list", lsblk=l_empty, tools=["lsblk"]))
    r.scenario("usb list: lsblk missing", S("usb_list", lsblk=l_ok, tools=[]))
    r.scenario("usb list: lsblk fails", S("usb_list", lsblk=l_ok, tools=["lsblk"], lsblk_rc=1))
    r.scenario("usb list: lsblk prints garbage", S("usb_list", lsblk=str(write(w / "garbage.txt", "not json")), tools=["lsblk"]))
    bs = lambda **kw: S("burn", **{"iso": str(w / "some.iso"), "device": str(devfile), "lsblk": l_ok, "tools": ["lsblk"], "block": True, **kw})  # noqa: E731
    r.scenario("burn: yes, as a normal user (sudo dd)", bs(yes=True), expect='done: ')
    r.scenario("burn: yes, as root (no sudo)", bs(yes=True, euid=0))
    r.scenario("burn: confirmation typed correctly", bs(stdin=f"{devfile} \n"))
    r.scenario("burn: wrong confirmation", bs(stdin="nope\n"))
    r.scenario("burn: no input at all", bs(stdin=""))
    r.scenario("burn: not a block device", bs(yes=True, block=False))
    r.scenario("burn: device does not exist", bs(yes=True, device=str(w / "missing-dev")))
    r.scenario("burn: iso does not exist", bs(yes=True, iso=str(w / "missing.iso")))
    r.scenario("burn: not a usb disk", bs(yes=True, device=str(other), lsblk=l_none))
    r.scenario("burn: mounted", bs(yes=True, lsblk=l_mounted))
    r.scenario("burn: other disk with model None and many mounts", bs(yes=True, device=str(other)))
    r.scenario("burn: dd fails", bs(yes=True, dd_rc=1))
    r.scenario("burn: sync fails", bs(yes=True, sync_rc=1))
    r.scenario("burn: lsblk missing", bs(yes=True, tools=[]))

    # ------------------------------------------------------------ json / jsonc / toml / util
    jd = w / "jsoncases"
    for i, text in enumerate(JSON_CASES):
        f = write(jd / f"{i:03d}.json", text.encode("utf-8", "surrogatepass"))
        r.scenario(f"json case {i:03d} {text[:30]!r}", S("json", file=str(f)))
    for i, text in enumerate(JSONC_CASES):
        f = write(jd / f"c{i:03d}.jsonc", text)
        r.scenario(f"jsonc case {i:03d}", S("jsonc", file=str(f)))
    for i, text in enumerate(TOML_OK):
        f = write(jd / f"t{i:03d}.toml", text.encode("utf-8"))
        r.scenario(f"toml ok {i:03d}", S("toml", file=str(f)))
    for i, text in enumerate(TOML_BAD):
        f = write(jd / f"tb{i:03d}.toml", text.encode("utf-8"))
        r.scenario(f"toml bad {i:03d}", S("toml", file=str(f)))
    for i, text in enumerate(TOML_UNSUPPORTED):
        f = write(jd / f"tu{i:03d}.toml", text.encode("utf-8"))
        # Documented difference: the C++ reader refuses what it does not support; the oracle accepts it.
        r.documented_difference(f"toml unsupported {i:03d}", S("toml", file=str(f)))
    sizes = [0, 1, 1023, 1024, 1025, 1536, 1048575, 1048576, 5 * 1024**3, 12 * 1024**3, 1024**4, 5 * 1024**4, 1099511627775, 123456789012]
    r.scenario("util: sizes, sha256, dedupe, sway patch", S("util", sizes=sizes, file=str(src / "sway/base.conf"), sway_file=str(src / "sway/base.conf")))
    r.scenario("util: sway patch with CRLF and odd line separators",
               S("util", sizes=[1], sway_file=str(w / "odd.conf"), file=str(write(w / "odd.conf", "a\r\nexec swayidle x \\\r\n  y\r\nb\x0bc\x0cd\x1ce\u0085f\u2028g\nexec swayidle one\nlost\nz\n"))))
    r.scenario("util: sha256 of a large file", S("util", sizes=[1], file=str(write(w / "big.bin", bytes(range(256)) * 9000))))
    r.scenario("util: missing file", S("util", sizes=[1], file=str(w / "missing.bin")))
    r.scenario("util: sway patch of a binary file", S("util", sizes=[1], file=str(w / "big.bin"), sway_file=str(w / "big.bin")))
