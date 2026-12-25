"""Prepare a VR Mods Hub integration patch without editing the Hub checkout."""
import argparse
import difflib
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import textwrap
import zipfile
from check_apk import check

ROOT = Path(__file__).resolve().parents[2]
APP = "app/src/main/"
ART = "    'gta4-quest': {a:'#102630',b:'#43867e',label:'GTA IV',kicker:'LIBERTY CITY / VR',type:'city'},\n"


def release(entry, apk, pack, signer, build_tools):
    if not re.fullmatch("[0-9a-f]{64}", signer):
        raise SystemExit("Supply the trusted release certificate SHA-256 in lowercase.")
    java = Path(os.environ["JAVA_HOME"]) / "bin/java.exe"
    verify = subprocess.check_output([java, "-jar", build_tools / "lib/apksigner.jar",
        "verify", "--print-certs", apk], text=True)
    certs = re.findall(r"Signer #\d+ certificate SHA-256 digest: (\w+)", verify)
    if certs != [signer] or "CN=Android Debug" in verify:
        raise SystemExit("Expected a single trusted, non-debug release signer.")
    result = subprocess.check_output([build_tools / "aapt.exe", "dump", "badging", apk],
                                     encoding="utf-8", errors="replace")
    match = re.search(r"package: name='([^']+)' versionCode='(\d+)' versionName='(\d+\.\d+\.\d+)'", result)
    if not match or match[1] != entry["packageName"] or "application-debuggable" in result:
        raise SystemExit("Wrong package, invalid version or debuggable build.")
    version = match[3]
    if apk.name != f"gta4-quest-{version}.apk":
        raise SystemExit(f"Expected gta4-quest-{version}.apk")
    check(apk)
    if pack.name != f"VRMods-gta4-quest-{version}.vrmod":
        raise SystemExit(f"Expected VRMods-gta4-quest-{version}.vrmod")
    with zipfile.ZipFile(pack) as z:
        if z.namelist() != [apk.name] or z.read(apk.name) != apk.read_bytes():
            raise SystemExit("The mod file does not hold this APK.")
    entry.update(updatePolicy="apk", assetPattern="VRMods-gta4-quest-*.vrmod",
        apkEntryPattern="gta4-quest-*.apk", signerSha256=signer,
        latestVerifiedTag="v" + version, latestVerifiedVersionCode=int(match[2]),
        latestVerifiedVersionName=version, latestVerifiedAssetDigest=hashlib.sha256(pack.read_bytes()).hexdigest())


def patch(hub, entry):
    def read(path):
        return (hub / APP / path).read_text(encoding="utf-8")

    def diff(path, old, new):
        return "".join(difflib.unified_diff(old.splitlines(True), new.splitlines(True),
                                             "a/" + APP + path, "b/" + APP + path))

    catalog = read("assets/catalog.json")
    data = json.loads(catalog)
    mods = data["mods"]
    if data.get("schemaVersion") != 1:
        raise SystemExit("Unsupported Hub catalog schema.")
    existing = next((m for m in mods if m["id"] == entry["id"]), None)
    if existing:
        if existing["packageName"] != entry["packageName"]:
            raise SystemExit("Another package owns this Hub id.")
        if existing.get("signerSha256") and existing["signerSha256"] != entry.get("signerSha256"):
            raise SystemExit("Refusing to change an existing signer.")
        if existing.get("latestVerifiedVersionCode", 0) > entry.get("latestVerifiedVersionCode", 0):
            raise SystemExit("Refusing a catalog downgrade.")
        updated = dict(existing, **entry)
        before = textwrap.indent(json.dumps(existing, ensure_ascii=False, indent=2), "    ")
        if catalog.count(before) != 1:
            raise SystemExit("Cannot safely locate the existing entry.")
        after = textwrap.indent(json.dumps(updated, ensure_ascii=False, indent=2), "    ")
        rendered = catalog.replace(before, after)
    else:
        if any(m["packageName"] == entry["packageName"] for m in mods):
            raise SystemExit("This package already has a different Hub id.")
        pos = catalog.rindex("\n  ]")
        rendered = catalog[:pos] + ",\n" + textwrap.indent(
            json.dumps(entry, ensure_ascii=False, indent=2), "    ") + catalog[pos:]
        if json.loads(rendered)["mods"] != mods + [entry]:
            raise SystemExit("Unexpected catalog layout.")
    result = diff("assets/catalog.json", catalog, rendered)
    manifest = read("AndroidManifest.xml")
    query = '<package android:name="' + entry["packageName"] + '" />'
    if query not in manifest:
        if manifest.count("</queries>") != 1:
            raise SystemExit("Unsupported Hub manifest.")
        result += diff("AndroidManifest.xml", manifest, manifest.replace(
            "</queries>", "    " + query + "\n    </queries>"))
    js = read("assets/hub.js")
    if "'gta4-quest':" not in js:
        if js.count("const art = {\n") != 1:
            raise SystemExit("Unsupported Hub artwork table.")
        result += diff("assets/hub.js", js, js.replace("const art = {\n", "const art = {\n" + ART))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("hub", type=Path)
    parser.add_argument("--out", type=Path, default=ROOT / "out/hub.patch")
    parser.add_argument("--apk", type=Path)
    parser.add_argument("--pack", type=Path)
    parser.add_argument("--signer")
    parser.add_argument("--build-tools", type=Path)
    args = parser.parse_args()
    entry = json.loads((ROOT / "hub/catalog.json").read_text(encoding="utf-8"))
    if args.apk or args.pack or args.signer or args.build_tools:
        if not all((args.apk, args.pack, args.signer, args.build_tools)):
            parser.error("Release mode needs --apk, --pack, --signer and --build-tools together.")
        release(entry, args.apk, args.pack, args.signer, args.build_tools)
    content = patch(args.hub, entry)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(content.encode())
    print(entry["updatePolicy"], args.out)
