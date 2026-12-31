#!/usr/bin/env python3
"""A PS5 build that calls a system function a title doesn't have still links, then crashes when it gets there (statfs did,
2026-12-30). This compares what the built program wants with what a title's libraries offer.
usage: check_imports.py <build folder>   (build/ps5/app_beta; reads its ps5-link/llvm-pie.elf)"""
import glob, os, subprocess, sys

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
nm = os.path.join(os.environ.get("LLVM_BIN", "/opt/homebrew/opt/llvm/bin"), "llvm-nm")
KNOWN = {"link", "pathconf", "readlink", "symlink"}  # libc++'s <filesystem> mentions them; nothing of ours gets there


def symbols(path, which):
    out = subprocess.run([nm, "-D", which, path], capture_output=True, text=True, check=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.strip()}


link = os.path.join(sys.argv[1], "ps5-link")
weak = {l.split()[-1] for l in subprocess.run([nm, "-D", "--undefined-only", os.path.join(link, "llvm-pie.elf")], capture_output=True, text=True, check=True).stdout.splitlines() if l.split()[-2:-1] in (["w"], ["v"])}
offered = set()
for lib in glob.glob(os.path.join(root, "build/ps5/sdk-m/target/lib/*.so")) + glob.glob(os.path.join(link, "*.so")):
    if "_sys" not in os.path.basename(lib) and "_web" not in os.path.basename(lib):  # those are for system programs
        offered |= symbols(lib, "--defined-only")
missing = sorted(symbols(os.path.join(link, "llvm-pie.elf"), "--undefined-only") - weak - offered - KNOWN)
if missing:
    sys.exit("PS5: these aren't in a title's libraries and would crash when called: " + ", ".join(missing))
print("PS5: every system call it makes is one a title has")
