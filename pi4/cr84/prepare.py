# SPDX-License-Identifier: MPL-2.0
"""Prepare a private build tree without modifying the checkout."""
import shutil
import subprocess
import sys
from hashlib import sha256
from pathlib import Path

here = Path(__file__).resolve().parent
if len(sys.argv) != 3:
    raise SystemExit("Usage: python3 prepare.py BCM4345C0.hcd NEW_OUTPUT_DIR")
blob = Path(sys.argv[1]).read_bytes()
if sha256(blob).hexdigest() != "51c45e77ddad91a19e96dc8fb75295b2087c279940df2634b23baf71b6dea42c":
    raise SystemExit("Wrong BCM4345C0.hcd revision. See README.md.")
out = Path(sys.argv[2]).resolve()
tree = here.parents[1] / "emu68"
if tree in out.parents:
    raise SystemExit("Use a directory outside the emu68 tree")
for name in ("capstone", "libdeflate", "tiny-stl"):
    if not (tree / "external" / name / "CMakeLists.txt").is_file():
        raise SystemExit("Initialize the git submodules before building")
out.mkdir(parents=True, exist_ok=False)
k = out / "kernel"
shutil.copytree(tree, k / "emu68", ignore=shutil.ignore_patterns(".git"))
subprocess.run(["patch", "--batch", "-p1", "-i", str(here / "platform.patch")], cwd=k, check=True)
# Preserve the base version string of the tested image. Skip installer assets.
cm = k / "emu68" / "CMakeLists.txt"
s = cm.read_text().replace("get_verstring(VERSTRING)", 'set(VERSTRING "$VER: Emu68 1.1.0-beta.2 (13.12.2026) git:a54e8b0,dirty")')
s = s.replace("get_git_sha(GIT_SHA)", "set(GIT_SHA a54e8b095a4f37b9d12f4ef853ca81b4cef63078)")
cm.write_text(s.replace("download_raspi_firmware()", "# kernel-only build"))
dest = out / "cr84"
shutil.copytree(here / "src", dest / "src")
for name in ("compile.py", "sources.sha256", "isolation.py"):
    shutil.copyfile(here / name, dest / name)
with (dest / "src/firmware42.h").open("w") as fp:
    fp.write("/* BCM4345C0.hcd from the project firmware set */\nstatic const unsigned char fw42[] = {\n")
    for pos in range(0, len(blob), 32):
        fp.write(",".join(map(str, blob[pos:pos+32])) + ",\n")
    fp.write("};\n")

# Keep base platform metadata reproducible in the private copy. Recovery
# was compiled two seconds after the bus check in the original build.
ppc = k / "emu68/src/ppc/CMakeLists.txt"
ppc.write_text(ppc.read_text().replace("get_verstring(VERSTRING)",
    'set(VERSTRING "$VER: Emu68-PowerPC-ROM 0.1.0 (13.12.2026) git:a54e8b0,dirty")'))
recovery = k / "emu68/src/psmac/psmac_recovery.c"
recovery.write_text(recovery.read_text().replace("__TIME__", '"21:34:47"'))
