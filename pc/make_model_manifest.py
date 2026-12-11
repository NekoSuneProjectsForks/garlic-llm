"""The files the lite packages download at their first start (chat/lite.inc), from a folder of model files.

Writes manifest.json into OUT, and with --split each weights file split into parts there (for GitHub releases, whose
files hold 2 GiB at most). Without --split the .bin files are not copied: upload them as they are, next to
manifest.json. Then put the files where the app can fetch them:

  GitHub release   (with --split) gh release create models-1.22 OUT/* --prerelease --latest=false
                   (the app looks there by default: https://github.com/<repo>/releases/download/models-1.22)
  Hugging Face     upload manifest.json and the .bin files to a model repository (no --split: files up to 50 GB), and put
                   https://huggingface.co/<you>/<repo>/resolve/main in /data/GarlicLLM/models_url.txt on the console
  Your own server  any web server (nginx, python -m http.server, a Docker container on a Pi) serving manifest.json and
                   the .bin files (or the parts) from one folder, and its
                   address, e.g. http://192.168.1.10:8080, in /data/GarlicLLM/models_url.txt

Run: python pc/make_model_manifest.py <folder with the .bin files> <OUT> [--split]
"""

import hashlib
import json
import os
import sys

PART = int(os.environ.get("PART_MB", "1900")) << 20   # under GitHub's 2 GiB per file
NAMES = ["qwen3.5-9b-q4s.bin", "qwen3.5-9b-mtp.bin", "bonsai-2.5-27b-t1.bin", "parakeet-v3-q4i.bin",
         "nemotron-3.5-asr-q4i.bin", "chatterbox-t3.bin", "chatterbox-s3gen-mf.bin", "qwen3.5-4b-q4i.bin"]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    split = "--split" in sys.argv
    if len(args) != 2:
        sys.exit(__doc__)
    src, out = args
    os.makedirs(out, exist_ok=True)
    files = []
    for name in NAMES:
        path = os.path.join(src, name)
        if not os.path.exists(path):
            continue
        size = os.path.getsize(path)
        whole = hashlib.sha256()
        parts = []
        with open(path, "rb") as f:
            if not split:   # (the file is uploaded as it is: only its sum)
                for b in iter(lambda: f.read(1 << 22), b""):
                    whole.update(b)
            k = 0
            while split:
                pname = f"{name}.part{k}"
                ph = hashlib.sha256()
                n = 0
                with open(os.path.join(out, pname), "wb") as o:
                    while n < PART:
                        b = f.read(min(1 << 22, PART - n))
                        if not b:
                            break
                        whole.update(b)
                        ph.update(b)
                        o.write(b)
                        n += len(b)
                if n == 0:
                    os.remove(os.path.join(out, pname))
                    break
                parts.append({"name": pname, "size": n, "sha256": ph.hexdigest()})
                print(f"  {pname}: {n} bytes")
                k += 1
        entry = {"name": name, "size": size, "sha256": whole.hexdigest()}
        if split:
            entry["parts"] = parts
        files.append(entry)
        print(f"{name}: {size} bytes, sha256 {entry['sha256']}")
    if not files:
        sys.exit(f"no model files in {src} (looked for {', '.join(NAMES)})")
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump({"version": "1.22", "files": files}, f, indent=1)
    print(f"{len(files)} files and manifest.json in {out}")


if __name__ == "__main__":
    main()
