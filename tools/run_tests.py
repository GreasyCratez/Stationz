#!/usr/bin/env python3
"""Builds and runs Stationz's tests (tests/<name>.cpp) with the SDK's zig, native. Exit code = the first failure.

    python tools/run_tests.py            all tests
    python tools/run_tests.py plugin     one test
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
TESTS = ["load_test", "filter_test", "fx_test", "plugin_test"]


def compiler():
    for py in (os.path.join(SDK, ".sdk-tools", "zigenv", "Scripts", "python.exe"),
               os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python")):
        if os.path.isfile(py):
            return [py, "-m", "ziglang", "c++"]
    sys.exit("No zig in %s/.sdk-tools: run `python tools/build.py examples/SimpleSynth` in the SDK once." % SDK)


def main():
    names = [a + ("" if a.endswith("_test") else "_test") for a in sys.argv[1:]] or TESTS
    os.makedirs(os.path.join(PROJ, "build"), exist_ok=True)
    env = dict(os.environ, MPC_PLUGIN_FOLDER=PROJ)
    for name in names:
        exe = os.path.join(PROJ, "build", name + (".exe" if os.name == "nt" else ""))
        print("== " + name, flush=True)
        subprocess.check_call(compiler() + ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Wshadow", "-Werror",
                                            "-I" + os.path.join(PROJ, "src"), "-I" + os.path.join(SDK, "framework"),
                                            os.path.join(PROJ, "tests", name + ".cpp"), "-o", exe])
        r = subprocess.call([exe], cwd=PROJ, env=env)
        if r:
            sys.exit(r)


if __name__ == "__main__":
    main()
