#!/usr/bin/env python3
"""Sign a new XXX-TOOLS build and publish it on GitHub, so every copy updates itself.

  git clone https://github.com/<SP_UPDATE_REPO> update-repo
  python3 tools/publish_update.py --exe build/win/XXX-TOOLS.exe --key PATH/xxx-tools-update-key.pem \
      --notes notes.txt --repo-dir update-repo [--dry-run]

What it does:
  1. Reads the version from src/core/common.h (SP_APP_VERSION) and checks the exe says the same version.
  2. Signs the exe: ECDSA P-256 over SHA-256, written as 128 hex characters (r then s) to XXX-TOOLS.exe.sig.
     This is exactly what src/win/update_win.cpp checks with Windows' own crypto.
  3. Checks the key matches the public key built into the app (kUpdateKey), so a wrong key is never published.
  4. In the clone of the update repo (SP_UPDATE_REPO) it writes update/<version>/XXX-TOOLS.exe,
     XXX-TOOLS.exe.sig and notes.txt, then update/version.txt, commits and pushes to main.
     Copies of XXX-TOOLS read github.com/<repo>/raw/main/update/version.txt every 3 hours and download
     update/<version>/ when it's newer. (Files in the repo rather than GitHub releases, because Claude's
     GitHub access can push commits but can't create releases.)

--dry-run writes and commits nothing; it only makes the signed files in ./release-out.

KEEP THE KEY PRIVATE. Anyone who has it can publish updates that install themselves on every PC running
XXX-TOOLS, as administrator. Never put it in the app folder, the source zip or the GitHub repo.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature, encode_dss_signature

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read_define(name):
    text = open(os.path.join(SRC, "src", "core", "common.h"), encoding="utf-8").read()
    m = re.search(r'#define\s+%s\s+"([^"]+)"' % name, text)
    if not m:
        sys.exit("Couldn't find %s in src/core/common.h" % name)
    return m.group(1)


def app_public_key():
    text = open(os.path.join(SRC, "src", "win", "update_win.cpp"), encoding="utf-8").read()
    m = re.search(r"kUpdateKey\[64\]\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        sys.exit("Couldn't find kUpdateKey in src/win/update_win.cpp")
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(1)))
    if len(data) != 64:
        sys.exit("kUpdateKey should be 64 bytes, found %d" % len(data))
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--key", required=True, help="the private update key (PEM)")
    ap.add_argument("--notes", required=True, help="what's new, plain text (shown in Settings > Updates)")
    ap.add_argument("--repo-dir", help="a git clone of the update repo (SP_UPDATE_REPO); not needed with --dry-run")
    ap.add_argument("--out", default="release-out")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    if not a.dry_run and not a.repo_dir:
        sys.exit("--repo-dir is needed (a git clone of the update repo), or use --dry-run")

    version = read_define("SP_APP_VERSION")
    repo = read_define("SP_UPDATE_REPO")
    if repo.startswith("OWNER/"):
        sys.exit("SP_UPDATE_REPO in src/core/common.h still says OWNER/...: set the real GitHub repo first")

    exe = open(a.exe, "rb").read()
    four = version if version.count(".") == 3 else version + ".0"
    if four.encode("utf-16-le") not in exe:
        sys.exit("The exe doesn't contain version %s: rebuild it after changing SP_APP_VERSION and res/app.rc" % four)

    key = serialization.load_pem_private_key(open(a.key, "rb").read(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        sys.exit("The key must be an ECDSA P-256 private key")
    nums = key.public_key().public_numbers()
    if nums.x.to_bytes(32, "big") + nums.y.to_bytes(32, "big") != app_public_key():
        sys.exit("This key doesn't match the public key built into XXX-TOOLS (kUpdateKey): copies wouldn't accept it")

    der = key.sign(exe, ec.ECDSA(hashes.SHA256()))
    r, s = decode_dss_signature(der)
    sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    # check it the way the app will: r||s against the public key
    key.public_key().verify(encode_dss_signature(int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big")),
                            exe, ec.ECDSA(hashes.SHA256()))

    os.makedirs(a.out, exist_ok=True)
    shutil.copyfile(a.exe, os.path.join(a.out, "XXX-TOOLS.exe"))
    open(os.path.join(a.out, "XXX-TOOLS.exe.sig"), "w").write(sig.hex() + "\n")
    shutil.copyfile(a.notes, os.path.join(a.out, "notes.txt"))
    print("Signed XXX-TOOLS %s (sha256 %s)" % (version, hashlib.sha256(exe).hexdigest()))
    if a.dry_run:
        print("Dry run: nothing published. Signed files are in " + a.out)
        return

    repo_dir = os.path.abspath(a.repo_dir)
    if not os.path.isdir(os.path.join(repo_dir, ".git")):
        sys.exit("--repo-dir must be a git clone of https://github.com/" + repo)
    dest = os.path.join(repo_dir, "update", version)
    os.makedirs(dest, exist_ok=True)
    for f in ("XXX-TOOLS.exe", "XXX-TOOLS.exe.sig", "notes.txt"):
        shutil.copyfile(os.path.join(a.out, f), os.path.join(dest, f))
    # version.txt last: copies only look for a version once its files are there
    open(os.path.join(repo_dir, "update", "version.txt"), "w").write(version + "\n")
    git = ["git", "-C", repo_dir]
    subprocess.run(git + ["add", "update"], check=True)
    subprocess.run(git + ["commit", "-q", "-m", "XXX-TOOLS " + version], check=True)
    subprocess.run(git + ["-c", "push.negotiate=true", "push", "origin", "HEAD:main"], check=True)
    print("Published XXX-TOOLS %s: https://github.com/%s/tree/main/update/%s" % (version, repo, version))


if __name__ == "__main__":
    main()
