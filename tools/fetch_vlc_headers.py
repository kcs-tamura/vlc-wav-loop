#!/usr/bin/env python3
"""VLC 3.0.x の公式ソース tarball から include/ だけを取り出す。

使い方: python tools/fetch_vlc_headers.py <バージョン> <出力ディレクトリ>
  例: python tools/fetch_vlc_headers.py 3.0.23 build/vlc-3.0.23

download.videolan.org の vlc-<ver>.tar.xz を取得し、固定した sha256 で検証して、
include/ と COPYING.LIB だけを展開する (VLC のソースをリポジトリに入れないため)。
tarball が出力ディレクトリの親に既にあれば、ダウンロードは行わない。
"""
import hashlib
import sys
import tarfile
import urllib.request
from pathlib import Path

BASE = "https://download.videolan.org/pub/videolan/vlc"

# 公式の <tarball>.sha256 (download.videolan.org) で確認して固定した値。
# 対応バージョンを増やすときは、公式の .sha256 を確認してここへ追記する。
SHA256 = {
    "3.0.23": "e891cae6aa3ccda69bf94173d5105cbc55c7a7d9b1d21b9b21666e69eff3e7e0",
}


def main(version, out_dir):
    out = Path(out_dir)
    if (out / "include" / "vlc_plugin.h").exists():
        print("headers already present:", out)
        return 0
    expected = SHA256.get(version)
    if expected is None:
        print(f"no pinned sha256 for {version}; check {BASE}/{version}/vlc-{version}.tar.xz.sha256 and add it")
        return 1
    out.mkdir(parents=True, exist_ok=True)
    name = f"vlc-{version}.tar.xz"
    tar_path = out.parent / name
    if not tar_path.exists():
        print("downloading", f"{BASE}/{version}/{name}")
        urllib.request.urlretrieve(f"{BASE}/{version}/{name}", tar_path)
    actual = hashlib.sha256(tar_path.read_bytes()).hexdigest()
    if expected.lower() != actual.lower():
        print("sha256 mismatch:", expected, actual)
        return 1
    prefix = f"vlc-{version}/"
    with tarfile.open(tar_path, "r:xz") as tf:
        for m in tf:
            rel = m.name[len(prefix):] if m.name.startswith(prefix) else None
            if rel and (rel.startswith("include/") or rel in ("COPYING.LIB", "COPYING")):
                m.name = rel
                tf.extract(m, out, filter="data")
    print("extracted to", out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
