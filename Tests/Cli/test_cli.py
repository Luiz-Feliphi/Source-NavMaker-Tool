"""End to end test of navmaker: python test_cli.py <navmaker.exe>. Exit 77 = game files absent, rest passed."""
import json, os, struct, subprocess, sys, tempfile, time
from pathlib import Path

EXE = str(Path(sys.argv[1]).resolve())
STEAM = Path(os.environ.get("NM_STEAM", "C:/Program Files (x86)/Steam/steamapps/common"))
MAP = STEAM / "Team Fortress 2/tf/maps/koth_viaduct.bsp"
failed = checks = 0


def check(ok, what):
    global failed, checks
    checks += 1
    if not ok:
        failed += 1
        print("FAILED", what)


def run(*args, stdin=None):
    r = subprocess.run([EXE, *map(str, args), "--json"], capture_output=True, input=stdin, timeout=300)
    lines = [json.loads(x) for x in r.stdout.decode("utf-8").splitlines()]      # raises on any broken line
    check(lines[0]["t"] == "start" and lines[-1]["t"] == "end", f"first and last line of {args[:1]}")
    return r.returncode, lines


def of(lines, t):
    return [x for x in lines if x["t"] == t]


def wrong(*args):
    code, lines = run(*args)
    check(code == 2 and lines[-1]["status"] == "failed" and lines[-1]["error"], f"wrong usage: {args}")


def usage(tmp):
    bsp, nav = tmp / "a.bsp", tmp / "a.nav"
    bsp.write_bytes(b"VBSP" + bytes(50))
    nav.write_bytes(b"old")
    wrong("fly")
    wrong("generate", bsp, "-o", tmp / "x.nav")                                 # no game
    wrong("generate", bsp, "--game", "quake", "-o", tmp / "x.nav")
    wrong("generate", bsp, "--game", "tf2")                                     # no output
    wrong("generate", bsp, "--game", "tf2", "-o", bsp)                          # would replace the map
    wrong("generate", bsp, "--game", "tf2", "-o", bsp, "--force")
    wrong("generate", bsp, "--game", "tf2", "-o", nav)                          # exists
    wrong("generate", bsp, "--game", "tf2", "-o", tmp / "x.nav", "--report", bsp)
    wrong("generate", bsp, "--game", "tf2", "-o")
    wrong("optimize", nav, "--bsp", bsp)
    wrong("optimize", nav, "--bsp", bsp, "--dry-run", "--skip", "nothing")
    for bad in ("nope=1", "slope_limit", "slope_limit=", "slope_limit=nan", "slope_limit=7", "area_max_size=2.5", "step_size=0"):
        wrong("defaults", "--game", "tf2", "--set", bad)
    for bad in ("1,2", "1,2,3,4", "a,b,c", "nan,0,0"):
        wrong("defaults", "--game", "tf2", "--seed", bad)
    code, lines = run("generate", bsp, "--game", "tf2", "-o", tmp / "x.nav")    # a damaged map
    check(code == 1 and lines[-1]["status"] == "failed", "damaged map fails")
    check(bsp.read_bytes()[:4] == b"VBSP" and nav.read_bytes() == b"old" and not (tmp / "x.nav").exists(), "nothing was touched")


def defaults():
    for game, sub in (("gmod", 0), ("tf2", 2), ("css", 1), ("hl2mp", 0)):
        d = of(run("defaults", "--game", game, "--set", "slope_limit=0.5", "--set", "extra_seeds=true")[1], "defaults")[0]
        check(d["game"] == game and d["version"] == 16 and d["subversion"] == sub, f"defaults of {game}")
        check(d["settings"]["slope_limit"] == 0.5 and d["settings"]["extra_seeds"] is True, "--set is applied")


def read_view(path):
    data = path.read_bytes()
    check(data[:4] == b"NMVW" and struct.unpack_from("<I", data, 4)[0] == 1, "view header")
    at, chunks = 8, []
    while at < len(data):
        size = struct.unpack_from("<I", data, at + 4)[0]
        chunks.append((data[at:at + 4].decode(), data[at + 8:at + 8 + size]))
        at += 8 + size
    check(at == len(data), "view chunks fill the file")
    return chunks


def view(nav, out, areas, links):
    code, _ = run("view", MAP, "--nav", nav, "--nav", nav, "-o", out)
    chunks = read_view(out)
    check(code == 0 and [c[0] for c in chunks] == ["BNDS", "TRIS", "SPWN", "NAVM", "NAVM"], "view chunks")
    lo_hi = struct.unpack("<6f", chunks[0][1])
    tris = chunks[1][1]
    count = struct.unpack_from("<I", tris)[0]
    check(len(tris) == 4 + 44 * count and count > 1000, "triangle records")
    walkable = sum(tris[4 + 44 * i + 41] for i in range(count))
    check(0 < walkable < count / 2, f"some triangles are walkable: {walkable} of {count}")
    mesh, at, seen, inside = chunks[3][1], 4, 0, True
    for _ in range(areas):
        f = struct.unpack_from("<12f", mesh, at + 8)
        inside &= all(lo_hi[k % 3] - 64 <= v <= lo_hi[3 + k % 3] + 64 for k, v in enumerate(f))
        n = struct.unpack_from("<I", mesh, at + 60)[0]
        seen += n
        at += 64 + 8 * n
    check(struct.unpack_from("<I", mesh)[0] == areas and seen == links and at + 4 == len(mesh), "area records")
    check(inside, "areas lie inside the map")


def cancel(tmp):
    out = tmp / "cancelled.nav"
    p = subprocess.Popen([EXE, "generate", str(MAP), "--game", "tf2", "-o", str(out), "--json", "--threads", "1"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    first = p.stdout.readline()
    check(b'"start"' in first, "cancel: started")
    t = time.time()
    last = first
    p.stdin.write(b"cancel\n")
    p.stdin.flush()                                                             # stdin stays open, as in the interface
    for last in p.stdout:
        pass
    code = p.wait(30)
    check(code == 3 and json.loads(last)["status"] == "cancelled", f"cancel: exit {code}")
    check(time.time() - t < 3, f"cancel: took {time.time() - t:.1f} s")
    check(not list(tmp.glob("cancelled*")), "cancel leaves no file")
    p.stdin.close()
    p.stdout.close()


def real_map(tmp):
    nav, report = tmp / "navegação 日本.nav", tmp / "r.json"
    code, lines = run("generate", MAP, "--game", "tf2", "-o", nav, "--analyze", "--report", report)
    check(code == 0 and nav.exists(), "generate")
    stages = [x["stage"] for x in of(lines, "stage")]
    check(len(stages) == len(set(stages)) and stages[:4] == ["bsp", "content", "collision", "sample"] and
          stages[-1] == "save", f"stages {stages}")
    s = of(lines, "summary")[0]
    r = json.loads(report.read_text("utf-8"))
    check(Path(s["output"]) == nav and r["areas"] == s["areas"], "summary and report agree")
    check(len(r["issues"]) == sum(r["issuesByKind"].values()) == sum(r["issuesBySeverity"].values()), "issue counts")
    i = of(run("info", nav)[1], "info")[0]
    check(i["areas"] > 1000 and i["bspSize"] == MAP.stat().st_size, "info")
    again = tmp / "again.nav"
    run("generate", MAP, "--game", "tf2", "-o", again, "--threads", "1")
    check(nav.read_bytes() == again.read_bytes(), "1 thread and all threads give the same file")
    before = nav.read_bytes()
    check(run("generate", MAP, "--game", "tf2", "-o", nav)[0] == 2 and nav.read_bytes() == before, "no overwrite")
    check(run("generate", MAP, "--game", "tf2", "-o", again, "--force", "--quick")[0] == 0 and
          again.read_bytes() != before, "--force replaces")
    check(run("analyze", nav)[0] == 0 and run("analyze", nav, "--bsp", MAP)[0] == 0, "analyze")
    code, lines = run("optimize", nav, "--bsp", MAP, "--dry-run")
    check(code == 0 and nav.read_bytes() == before and "output" not in of(lines, "summary")[0], "dry run writes nothing")
    better = tmp / "better.nav"
    code, lines = run("optimize", nav, "--bsp", MAP, "-o", better)
    check(code == 0 and better.exists() and "before" in of(lines, "summary")[0] and nav.read_bytes() == before, "optimize")
    view(nav, tmp / "v.nmview", i["areas"], i["connections"])
    cancel(tmp)


def example_map(bsp, tmp):
    """Large maps with their own content (over 1 GB packed into the file) and rolling terrain."""
    report = tmp / "example.json"
    code, _ = run("generate", bsp, "--game", "gmod", "--quick", "--analyze", "-o", tmp / "example.nav", "--force", "--report", report)
    check(code == 0, f"{bsp.name}: exit {code}")
    if code:
        return
    r = json.loads(report.read_text("utf-8"))
    kinds = r["issuesByKind"]
    afloat = kinds.get("off-ground", 0) + kinds.get("partly-off-ground", 0)
    check(kinds.get("bad-link", 0) <= 1, f"{bsp.name}: {kinds.get('bad-link')} bad links")
    check(afloat <= r["areas"] / 200, f"{bsp.name}: {afloat} of {r['areas']} areas leave the ground")
    print(f"{bsp.name}: {r['areas']} areas, {kinds.get('bad-link', 0)} bad links, {afloat} off the ground")


with tempfile.TemporaryDirectory() as folder:
    usage(Path(folder))
    defaults()
    check(run("games")[0] == 0, "games")
    if MAP.exists():
        real_map(Path(folder))
    for bsp in sorted(Path(__file__).resolve().parents[2].glob("Examples/*/maps/*.bsp")):
        example_map(bsp, Path(folder))
print(f"{checks} checks, {failed} failed")
sys.exit(1 if failed else 0 if MAP.exists() else 77)
