"""Assemble the Linux desktop runtime solely from the exported build tree."""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

root = Path.cwd()
target = Path(sys.argv[1]).resolve()
if target.exists():
    sys.exit(f"Refusing to overwrite {target}")
target.parent.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(root / "build_tools/scripts"))
import base


def copy(src, dest):
    src = Path(src)
    dest.parent.mkdir(parents=True, exist_ok=True)
    if src.is_dir():
        shutil.copytree(src, dest, dirs_exist_ok=True)
    else:
        shutil.copy2(src, dest)


def assemble(stage):
    conv = stage / "converter"
    sdk = stage / "editors/sdkjs"
    web = stage / "editors/web-apps"
    copy("sources.lock", stage / "sources.lock")
    copy("sdkjs/deploy/sdkjs", sdk)
    copy(
        "desktop-sdk/ChromiumBasedEditors/resources/local", sdk / "common/Images/local"
    )
    # Keep the desktop application, leaving out mobile, embed and offline help.
    shutil.copytree(
        "web-apps/deploy/web-apps",
        web,
        ignore=shutil.ignore_patterns("mobile", "embed", "ie", "*.map", "help"),
    )
    copy(
        "web-apps/apps/api/documents/index.html.desktop",
        web / "apps/api/documents/index.html",
    )
    copy("document-templates/new", conv / "empty")
    copy("dictionaries", stage / "dictionaries")
    for name in ["asana", "caladea", "crosextra", "openoffice", "ASC.ttf", "README.md"]:
        copy("core-fonts/" + name, stage / "fonts" / name)
    copy("core-fonts/opensans", stage / "fonts")
    for name in ["core", "sdkjs", "web-apps", "build_tools", "desktop-sdk"]:
        copy(name + "/LICENSE", stage / "licenses" / name / "LICENSE")
    for name in ["icu", "openssl"]:
        copy("deps/" + name + "/LICENSE", stage / "licenses" / name / "LICENSE")
    copy("deps/boost_1_72_0/LICENSE_1_0.txt", stage / "licenses/boost.txt")
    copy("document-templates/README.md", stage / "licenses/templates.md")
    for path in Path("core/Common/3dParty").rglob("*"):
        if path.is_file() and path.name.upper().startswith(
            ("LICENSE", "COPYING", "COPYRIGHT")
        ):
            copy(path, stage / "licenses" / path)
    for name in ["allfontsgen", "x2t", "allthemesgen"]:
        copy("core/build/bin/linux_64/" + name, conv / name)
    for path in Path("core/build/lib/linux_64").glob("*.so"):
        copy(path, conv / path.name)
    for name in ["libicudata.so.74", "libicuuc.so.74"]:
        copy("core/Common/3dParty/icu/linux_64/build/lib/" + name, conv / name)
    base.generate_doctrenderer_config(
        str(conv / "DoctRenderer.config"),
        "../editors/",
        "desktop",
        "",
        "../dictionaries",
    )
    env = dict(os.environ, LD_LIBRARY_PATH=str(conv))
    for binary in ["x2t", "allfontsgen", "allthemesgen"]:
        report = subprocess.check_output(
            ["ldd", "-r", conv / binary], env=env, text=True
        )
        if (
            "not found" in report
            or "undefined symbol" in report
            or "/opt/onlyoffice" in report
        ):
            sys.exit(report)
        for line in report.splitlines():
            if " => " not in line:
                continue
            name, value = line.strip().split(" => ", 1)
            if name.startswith("/lib64/ld-linux-"):
                continue
            if name != Path(name).name:
                sys.exit("Invalid SONAME: " + name)
            lib = Path(value.split(" (0x", 1)[0])
            if lib.parent == conv or name.startswith(
                (
                    "libstdc++.",
                    "libm.",
                    "libmvec.",
                    "libgcc_s.",
                    "libc.",
                    "libpthread.",
                    "libdl.",
                    "librt.",
                )
            ):
                continue
            if not lib.is_absolute() or not lib.is_file():
                sys.exit(f"Unexpected dependency: {line}")
            copy(lib, conv / name)
    subprocess.run(
        [
            conv / "allfontsgen",
            "--use-system=0",
            "--input=" + str(stage / "fonts"),
            "--allfonts=" + str(conv / "AllFonts.js"),
            "--selection=" + str(conv / "font_selection.bin"),
        ],
        cwd=conv,
        env=env,
        check=True,
    )
    subprocess.run(
        [
            conv / "allthemesgen",
            "--converter-dir=" + str(conv),
            "--src=" + str(sdk / "slide/themes"),
            "--allfonts=AllFonts.js",
            "--output=" + str(sdk / "common/Images"),
        ],
        cwd=conv,
        env=env,
        check=True,
    )
    for name in ["allthemesgen", "AllFonts.js", "font_selection.bin", "fonts.log"]:
        (conv / name).unlink(missing_ok=True)
    required = [
        sdk / "slide/themes/theme1/theme.bin",
        sdk / "common/Images/themes_thumbnail.png",
        sdk / "pdf/src/engine/drawingfile.wasm",
        sdk / "common/libfont/engine/fonts.wasm",
        web / "vendor/xregexp/xregexp-all-min.js",
        web / "apps/api/documents/api.js",
    ]
    for editor in ["document", "spreadsheet", "presentation", "pdf"]:
        required.append(web / f"apps/{editor}editor/main/index.html")
    for ext in ["docx", "xlsx", "pptx"]:
        required.append(conv / f"empty/default/new.{ext}")
    for path in required:
        if not path.is_file() or not path.stat().st_size:
            sys.exit(f"Missing {path}")
    for product in ["word", "cell", "slide"]:
        if (
            b"DesktopOfflineAppDocumentEndLoad"
            not in (sdk / product / "sdk-all.js").read_bytes()
        ):
            sys.exit("Desktop SDK missing: " + product)


with tempfile.TemporaryDirectory(dir=target.parent) as temp:
    stage = Path(temp) / "onlyoffice"
    assemble(stage)
    stage.rename(target)
print("Staged", target)
