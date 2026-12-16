#!/usr/bin/env python3
"""Signed index of everything on the download pages that the vX.Y.Z release file does not cover: the
Android apps, the Monzero Box images, the Android source, and the code of monzero.org itself.

  python3 utils/website/signed_downloads.py make --out DIR     # hash the files, write DIR/other-downloads.json
  python3 utils/website/signed_downloads.py sign --out DIR     # sign it with the release key (asks for the passphrase)
  python3 utils/website/signed_downloads.py check --out DIR    # signature, and every live file against the index

"make" hashes our own local build of each file, never the copy on the server, and stops if the hash
shown on the live site differs. It also packs the committed website/ folder (git archive of HEAD) as
monzero-website-<commit>.tar.gz, so the code of the site has a signed revision. Upload that archive
to downloads/ and the two index files to releases/ BEFORE deploying pages that link to them.
Run "make" again after each Android, Box or website release."""
import argparse, hashlib, json, os, re, subprocess, sys, time, urllib.error, urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = Path(os.environ.get("MONZERO_PROJECT", Path.home() / "projects/Monzero-App"))
SITE = os.environ.get("MONZERO_SITE", "https://monzero.org")
PAGES = ["download/android/index.html", "download/box/index.html", "download/source/index.html"]
# Where our own builds are kept
BUILDS = ["cake/release", "android/dist", "build/box-1.3.8-release", "build/appliance", "v1.1-dist/final"]
KEY = "4C37C618789F86D81FEF28DF390AEFB735F270D6"
PUBLIC_KEY = ROOT / "website/releases/monzero-release-public.asc"
NAME = "other-downloads.json"
WANTED = re.compile(r'href="(/downloads/(?:box/)?[A-Za-z0-9._-]+\.(?:apk|qcow2|vmdk|img\.xz|tar\.gz|zip))"')


def sha256(stream):
    h = hashlib.sha256(); size = 0
    for chunk in iter(lambda: stream.read(1 << 20), b""):
        h.update(chunk); size += len(chunk)
    return h.hexdigest(), size


def get(path, timeout=60):
    return urllib.request.urlopen(urllib.request.Request(SITE + path, headers={"User-Agent": "Mozilla/5.0"}), timeout=timeout)


def published_hash(path):
    """The SHA-256 the live site shows: the file's .sha256, or the box SHA256SUMS."""
    name = path.rsplit("/", 1)[1]
    sums = [path + ".sha256"]
    m = re.match(r"(/downloads/box/monzero-appliance-[0-9.]+)-(raspberrypi)?", path)
    if m:
        sums = [m.group(1) + ("-raspberrypi" if m.group(2) else "") + "-SHA256SUMS"]
    for s in sums:
        for line in get(s).read(65536).decode("utf-8", "replace").splitlines():
            f = re.fullmatch(r"([0-9a-f]{64}) [ *](?:.*/)?(\S+)", line.strip())
            if f and f.group(2) == name:
                return f.group(1)
    return None


def local_copy(name, want):
    for d in BUILDS:
        for p in sorted((PROJECT / d).rglob(name)):
            with open(p, "rb") as f:
                digest, size = sha256(f)
            if digest == want:
                return p, size
    return None, 0


def make(out):
    released = re.compile(r"monzero-v\d+\.\d+\.\d+-(?!dex-helper)")   # in that version's own signed file
    paths = sorted({p for page in PAGES for p in WANTED.findall((ROOT / "website" / page).read_text(encoding="utf-8"))
                    if not released.match(p.rsplit("/", 1)[1]) and "/monzero-website-" not in p})
    files, problems = [], []
    for path in paths:
        name = path.rsplit("/", 1)[1]
        want = published_hash(path)
        source, size = local_copy(name, want) if want else (None, 0)
        if not source:
            problems.append(f"{name}: " + ("no local build has the published SHA-256 " + want if want else "no published SHA-256 found"))
            continue
        files.append({"filename": name, "url": SITE + path, "size": size, "sha256": want})
        print(f"  {name}  {want[:16]}…  = {source}")
    if problems:
        sys.exit("!! nothing written:\n   " + "\n   ".join(problems))
    git = lambda *a: subprocess.run(["git", "-C", str(ROOT), *a], check=True, capture_output=True).stdout
    if git("status", "--porcelain", "--", "website").strip():
        print("note: website/ has uncommitted changes; the archive holds the committed version")
    commit = git("rev-parse", "HEAD").decode().strip()
    archive = out / f"monzero-website-{commit[:12]}.tar.gz"
    tar = git("archive", "--format=tar", f"--prefix=monzero-website-{commit[:12]}/", "HEAD", "website")
    archive.write_bytes(subprocess.run(["gzip", "-n9"], input=tar, check=True, capture_output=True).stdout)
    with open(archive, "rb") as f:
        digest, size = sha256(f)
    index = {"schema": "monzero-other-downloads-v1", "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
             "note": "Downloads that are not in a vX.Y.Z release file. Signed with the Monzero release key.", "files": files,
             "website": {"source_commit": commit, "filename": archive.name, "url": f"{SITE}/downloads/{archive.name}", "size": size, "sha256": digest,
                         "note": "Code of monzero.org. Files edited on the server (news, catalogs, signed exchange control files) can be newer."}}
    (out / NAME).write_text(json.dumps(index, indent=1) + "\n", encoding="utf-8")
    (out / (NAME + ".asc")).unlink(missing_ok=True)     # a signature of the old index
    print(f"wrote {out / NAME} ({len(files)} files) and {archive}")


def sign(out):
    env = {**os.environ, "GNUPGHOME": os.environ.get("GNUPGHOME", str(Path.home() / "monzero-release-keyring"))}
    print((out / NAME).read_text(encoding="utf-8"))
    if input("Sign this index with the release key? Type yes: ").strip() != "yes":
        sys.exit("not signed")
    subprocess.run(["gpgconf", "--kill", "gpg-agent"], env=env)
    subprocess.run(["gpg", "--pinentry-mode", "loopback", "--local-user", KEY, "--armor", "--yes", "--detach-sign",
                    "--output", str(out / (NAME + ".asc")), str(out / NAME)], env=env, check=True)
    verify(out)


def verify(out):
    import tempfile
    with tempfile.TemporaryDirectory() as home:
        env = {**os.environ, "GNUPGHOME": home}
        subprocess.run(["gpg", "-q", "--import", str(PUBLIC_KEY)], env=env, check=True, capture_output=True)
        r = subprocess.run(["gpg", "--status-fd", "1", "--verify", str(out / (NAME + ".asc")), str(out / NAME)], env=env, capture_output=True, text=True)
        if r.returncode or not re.search(rf"^\[GNUPG:\] VALIDSIG .*{KEY}", r.stdout, re.M):
            sys.exit("!! not a valid signature by the release key")
    print("signature: good")


def check(out):
    verify(out)
    index = json.loads((out / NAME).read_text(encoding="utf-8")); bad = 0
    for f in [*index["files"], index["website"]]:
        try:
            with get(f["url"].removeprefix(SITE), 600) as r:
                ok = sha256(r) == (f["sha256"], f["size"])
        except urllib.error.URLError as e:
            ok = False; print(f"   {e}")
        bad += not ok
        print(("ok       " if ok else "DIFFERS  ") + f["filename"])
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=["make", "sign", "check"]); ap.add_argument("--out", required=True, type=Path)
    a = ap.parse_args(); a.out.mkdir(parents=True, exist_ok=True)
    {"make": make, "sign": sign, "check": check}[a.action](a.out)
