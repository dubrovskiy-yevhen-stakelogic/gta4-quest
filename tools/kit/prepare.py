"""Prepare a standalone gta4-quest source tree. Never mutate the input tree."""
import argparse
import hashlib
import json
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], text=True).strip()


def dependencies(lock, cache):
    for name, item in lock["dependencies"].items():
        repo = ROOT / name
        rev = item["revision"]
        if not repo.exists():
            print("Preparing", name, flush=True)
            repo.mkdir(parents=True)
            git(repo, "init", "-q")
            git(repo, "config", "core.autocrlf", "false")
            git(repo, "config", "core.symlinks", "false")
        if not (repo / ".git").is_dir():
            raise SystemExit(f"Expected a dedicated Git checkout at {repo}")
        if not (repo / ".git/kit-ready").exists():
            if git(repo, "status", "--porcelain"):
                raise SystemExit(f"Unfinished dependency with local changes at {repo}")
            source = str(cache / name) if cache else item["url"]
            git(repo, "fetch", "-q", "--depth=1", source, rev)
            git(repo, "checkout", "-q", "--detach", rev)
            if item.get("patch"):
                git(repo, "apply", str(ROOT / item["patch"]))
            if name.endswith("/libmspack"):
                # Git for Windows checks these relative file links out as text.
                for row in git(repo, "ls-files", "-s", "cabextract/mspack").splitlines():
                    if row.startswith("120000 "):
                        link = repo / row.split("\t")[1]
                        src = (link.parent / link.read_text().strip()).resolve()
                        if not src.is_relative_to(repo) or not src.is_file():
                            raise SystemExit(f"Invalid dependency link {link}")
                        shutil.copyfile(src, link)
            (repo / ".git/kit-ready").write_text(rev)
        if git(repo, "rev-parse", "HEAD") != rev:
            raise SystemExit(f"Unexpected dependency revision at {repo}")


def inputs(lock, source):
    missing = []
    for name, item in lock["localInputs"].items():
        dest = ROOT / name
        if dest.is_file() and digest(dest.read_bytes()) == item["sha256"]:
            continue
        if dest.exists():
            raise SystemExit(f"Local input differs, refusing to overwrite {dest}")
        if source:
            src = source / name
            if not src.is_file():
                src = source / item["source"]
            if src.is_file():
                data = src.read_bytes()
                if digest(data) != item["sha256"] and item["text"]:
                    data = data.replace(b"\r\n", b"\n")
                if digest(data) != item["sha256"]:
                    raise SystemExit(f"Unexpected local input {src}")
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(data)
                continue
        missing.append(name)
    if missing:
        raise SystemExit(f"{len(missing)} private build inputs missing, starting with {missing[0]}. See BUILDING.md.")


def verify():
    manifest = json.loads((ROOT / "SOURCE_MANIFEST.json").read_text())
    for name, expected in manifest["files"].items():
        file = ROOT / name
        if not file.is_file() or digest(file.read_bytes()) != expected:
            raise SystemExit(f"Source verification failed for {name}")
    print(f"Verified {len(manifest['files'])} source files")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--verify", action="store_true", help="Check the pristine kit offline and exit")
    parser.add_argument("--inputs", type=Path, help="Local private build inputs")
    parser.add_argument("--cache", type=Path, help="Local pinned Git checkouts instead of downloads")
    args = parser.parse_args()
    if args.verify:
        verify()
    else:
        lock = json.loads((ROOT / "tools/kit/inputs.json").read_text())
        inputs(lock, args.inputs.resolve() if args.inputs else None)
        dependencies(lock, args.cache.resolve() if args.cache else None)
        print("Build inputs ready")
