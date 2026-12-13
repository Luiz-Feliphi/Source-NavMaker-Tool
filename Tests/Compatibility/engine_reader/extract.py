"""Cuts the NAV loading functions out of the Valve SDK at build time and writes them to a file in the build folder.
Nothing from the SDK is stored in this project. Usage: extract.py <sdk-root> <hl2_src-2018-root> <out.inc>"""
import re, sys

def read(path):
    with open(path, encoding="latin-1") as f:
        return f.read().split("\n")

def function(lines, cls, name):
    """Text of `Class::Name(...) {...}` from the signature line to the closing brace in column 0."""
    sig = re.compile(r"^[\w:<>\*&, ]*\b" + re.escape(cls) + "::" + re.escape(name) + r"\s*\(")
    for i, line in enumerate(lines):
        if sig.match(line):
            j = i
            while lines[j] != "{":
                j += 1
            k = j
            while lines[k] != "}":
                k += 1
            return "\n".join(lines[i:k + 1])
    sys.exit("function not found: %s::%s" % (cls, name))

def block(lines, start):
    for i, line in enumerate(lines):
        if line.startswith(start):
            k = i
            while lines[k] != "};":
                k += 1
            return "\n".join(lines[i:k + 1])
    sys.exit("block not found: " + start)

sdk, cs, out = sys.argv[1], sys.argv[2], sys.argv[3]
srv = sdk + "/src/game/server/"
nav_file, nav_mesh, nav_ladder = read(srv + "nav_file.cpp"), read(srv + "nav_mesh.cpp"), read(srv + "nav_ladder.cpp")
tf_area = read(srv + "tf/nav_mesh/tf_nav_area.cpp")
cs_area = read(cs + "/game/server/cstrike/cs_nav_area.cpp")

parts = ["// Generated from the Valve SDK by extract.py. Not stored in the project."]
for n in ("PlaceDirectory", "Reset", "IsKnown", "GetIndex", "AddPlace", "IndexToPlace", "Load"):
    parts.append(function(nav_file, "PlaceDirectory", n))
for cls, n in (("CNavArea", "Load"), ("CNavArea", "PostLoad"), ("CNavMesh", "Load")):
    parts.append(function(nav_file, cls, n))
parts.append(block(nav_file, "struct OneWayLink_t"))
parts.append(function(nav_file, "CNavMesh", "PostLoad"))
parts.append(function(nav_mesh, "HidingSpot", "Load"))
parts.append(function(nav_mesh, "HidingSpot", "PostLoad"))
parts.append(function(nav_ladder, "CNavLadder", "Load"))
parts.append(function(tf_area, "CTFNavArea", "Load"))
parts.append(function(cs_area, "CCSNavArea", "Load"))
with open(out, "w", encoding="latin-1") as f:
    f.write("\n\n".join(parts) + "\n")
