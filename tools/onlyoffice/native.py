"""Build the Linux converter and font/theme generators from build_tools' core graph."""

import argparse
import os
from pathlib import Path
import subprocess
import sys

root = Path.cwd()
tools = root / "build_tools"
party = root / "core/Common/3dParty"
deps = root / "deps"
parser = argparse.ArgumentParser()
parser.add_argument("--jobs", type=int, default=8)
args = parser.parse_args()
os.environ.update(
    PRODUCT_VERSION=(tools / "version").read_text().strip(),
    BUILD_NUMBER="0",
    OS_DEPLOY="linux_64",
)
os.chdir(tools)
sys.path[:0] = [
    str(tools / "scripts"),
    str(tools / "scripts/core_common/modules/android"),
]
import base
import config
import sln

config.parse()
projects = sln.get_projects("./sln.json", "linux_64")
options = base.qt_config("linux_64")
os.chdir(root)


def link(destination, src):
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_symlink():
        destination.symlink_to(src)


link(party / "heif/libheif/libheif/api/libheif", Path("/usr/include/libheif"))
boost = deps / "boost_1_72_0"
link(party / "boost/build/linux_64/include", boost)
link(party / "boost/build/linux_64/lib", boost / "stage/lib")
link(party / "v8_89/v8/include", deps / "vendor/v8/include")
link(party / "v8_89/v8/out.gn/linux_64/obj", deps / "vendor/v8/x86_64-linux/libv8/obj")

icu = party / "icu/linux_64/build"
for lib in ("libicuuc.so.74", "libicudata.so.74"):
    link(icu / lib, icu / "lib" / lib)

for p in map(Path, projects):
    if p.stem in ("docbuilder", "pluginsmanager", "ooxml_crypt"):
        continue
    print("Building", p.stem, flush=True)
    out = deps / (p.stem + ".build.log")
    with out.open("w") as log:

        def run(cmd):
            result = subprocess.run(
                cmd, cwd=p.parent, stdout=log, stderr=subprocess.STDOUT
            )
            if result.returncode:
                print("Failed:", out)
                sys.exit(result.returncode)

        run(
            [
                "qmake6",
                "-spec",
                "linux-clang",
                "-nocache",
                p.name,
                "CONFIG+=" + options,
                "QMAKE_CXXFLAGS_RELEASE=-O1",
                "QMAKE_CFLAGS_RELEASE=-O1 -Wno-error=incompatible-pointer-types -Wno-error=int-conversion",
                "QMAKE_LFLAGS+=-fuse-ld=lld",
                "-o",
                "Makefile.lyra",
            ]
        )
        m = p.parent / "Makefile.lyra"
        # libv8-node has no pointer compression or private V8 allocator headers.
        data = m.read_text().replace(
            "-DV8_COMPRESS_POINTERS", "-DDISABLE_MEMORY_LIMITATION"
        )
        m.write_text(data)
        run(["make", "-s", "-j" + str(args.jobs), "-f", m.name])
