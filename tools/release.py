#!/usr/bin/env python3
"""GROUVI - gera os arquivos de uma versão: manifest.txt (+ assinatura) e os executáveis das duas plataformas.
Uso: release.py --key updater-private.pem --linux build/Grouvi-linux --windows build/Grouvi.exe --out dist
A versão vem de src/core/version.h (única fonte). Exige OpenSSL 1.1.1+ no PATH. Só biblioteca padrão do Python."""
import argparse, hashlib, os, re, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def read_version():
    t = open(os.path.join(ROOT, "src/core/version.h"), encoding="utf-8").read()
    m = re.search(r'#define\s+GRV_VERSION\s+"(\d+\.\d+\.\d+)"', t)
    if not m: sys.exit("GRV_VERSION (X.Y.Z) não encontrada em version.h")
    return m.group(1)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--key", required=True, help="chave privada Ed25519 (PEM)")
    ap.add_argument("--linux", required=True); ap.add_argument("--windows", required=True)
    ap.add_argument("--out", default="dist"); ap.add_argument("--notes", default="")
    ap.add_argument("--version", help="(opcional) confere com version.h, ex.: a tag do git sem o 'v'")
    a = ap.parse_args()
    ver = read_version()
    if a.version and a.version != ver: sys.exit(f"Versão pedida ({a.version}) difere de version.h ({ver}). Atualize version.h antes de lançar.")
    os.makedirs(a.out, exist_ok=True)
    lines = ["grouvi-manifest=1", f"version={ver}", "notes=" + a.notes.replace("\n", " ")]
    for key, src, name in (("linux-x64", a.linux, "Grouvi-linux-x64"), ("windows-x64", a.windows, "Grouvi-windows-x64.exe")):
        if not os.path.isfile(src): sys.exit(f"Arquivo não encontrado: {src}")
        dst = os.path.join(a.out, name); shutil.copyfile(src, dst)
        data = open(dst, "rb").read()
        lines += [f"{key}.url={name}", f"{key}.sha256={hashlib.sha256(data).hexdigest()}", f"{key}.size={len(data)}"]
    mpath = os.path.join(a.out, "manifest.txt")
    open(mpath, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-inkey", a.key, "-rawin", "-in", mpath], capture_output=True)
    if sig.returncode != 0 or len(sig.stdout) != 64: sys.exit("Falha ao assinar: " + sig.stderr.decode(errors="replace"))
    open(mpath + ".sig", "w").write(sig.stdout.hex() + "\n")
    print(f"OK: versão {ver} -> {a.out}/ (manifest.txt, manifest.txt.sig e os 2 executáveis)")

main()
