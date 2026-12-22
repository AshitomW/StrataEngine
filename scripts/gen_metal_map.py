import json
import os
import re
import subprocess
import sys

spirv_cross, spv_file, out_map = sys.argv[1], sys.argv[2], sys.argv[3]
msl_file = sys.argv[4] if len(sys.argv) > 4 else (
    out_map[:-4] if out_map.endswith(".map") else ""
)

raw = subprocess.check_output([spirv_cross, spv_file, "--reflect"])
data = json.loads(raw)

# Map Metal buffer parameter names back to GLSL block type names by inspecting main0(...) in .metal
type_to_param = {}
if msl_file and os.path.exists(msl_file):
    with open(msl_file, "r", encoding="utf-8", errors="ignore") as mf:
        msl_src = mf.read()
    for m in re.finditer(r"(?:const\s+)?(?:device|constant)\s+(\w+)\s*&\s*(\w+)\s*\[\[buffer\(\d+\)\]\]", msl_src):
        type_name, param_name = m.group(1), m.group(2)
        type_to_param.setdefault(type_name, set()).add(param_name)

lines = []
for item in data.get("textures", []) + data.get("images", []):
    lines.append(f"tex {item['name']} {item['binding']}\n")

for item in data.get("ssbos", []):
    bname = item["name"]
    binding = item["binding"]
    lines.append(f"ssbo {bname} {binding}\n")
    for pname in sorted(type_to_param.get(bname, [])):
        if pname != bname:
            lines.append(f"ssbo {pname} {binding}\n")

for item in data.get("ubos", []):
    bname = item["name"]
    binding = item["binding"]
    lines.append(f"ubo {bname} {binding}\n")
    for pname in sorted(type_to_param.get(bname, [])):
        if pname != bname:
            lines.append(f"ubo {pname} {binding}\n")

for item in data.get("acceleration_structures", []):
    lines.append(f"as {item['name']} {item['binding']}\n")

with open(out_map, "w") as f:
    f.writelines(lines)
