#!/usr/bin/env python3
"""Stationz: test, build and check everything with Akai's MPC Plugin SDK.

    python tools/build_all.py          DSP tests, native build, skin, native + arm32 + arm64, host_sim, preset check, previews
    python tools/build_all.py test     DSP and plugin tests only

The skin comes from tools/make_skin.py (drawn from code, docs/DESIGN.md). The project lives in <sdk>/plugins/Stationz;
set MPC_SDK=/path/to/mpc-plugin-builder-sdk to build it from anywhere else. Works on Windows, macOS and Linux.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
NAME = "Stationz"
SLUG = "stationz"


def step(title, cmd, cwd=None):
    print("== " + title, flush=True)
    r = subprocess.call(cmd, cwd=cwd)
    if r != 0:
        sys.exit("FAILED: " + title)


def main():
    if not os.path.isfile(os.path.join(SDK, "tools", "build.py")):
        sys.exit("No MPC Plugin SDK at %s: put this folder in <sdk>/plugins/ or set MPC_SDK." % SDK)
    step("DSP and plugin tests", [sys.executable, os.path.join(HERE, "run_tests.py")])
    if len(sys.argv) > 1 and sys.argv[1] == "test":
        return
    build = [sys.executable, os.path.join(SDK, "tools", "build.py"), PROJ]
    step("native build (parameter list for the skin)", build + ["--target", "native"])
    step("skin", [sys.executable, os.path.join(HERE, "make_skin.py"), os.path.join(PROJ, "build", "params.json"),
                  os.path.join(PROJ, "skins"), "--preview", os.path.join(PROJ, "build", "skin-preview")])
    step("native + arm32 + arm64, validate", build)
    ext = ".dll" if os.name == "nt" else (".dylib" if sys.platform == "darwin" else ".so")
    lib = os.path.join(PROJ, "build", "native", SLUG + ext)
    host = os.path.join(SDK, ".sdk-tools", "host_sim" + (".exe" if os.name == "nt" else ""))
    step("host_sim (the MPC host's load sequence and quirks)", [host, lib, "test", "--wav", os.path.join(PROJ, "build", "test.wav")])
    check = os.path.join(SDK, ".sdk-tools", "preset_report_check" + (".exe" if os.name == "nt" else ""))
    if os.path.isfile(check):
        step("preset report (knobs follow a program pick)", [check, lib])
    step("page previews (build/preview)", [sys.executable, os.path.join(SDK, "tools", "preview_ui.py"), PROJ])
    print("\nOutput: " + os.path.join(PROJ, "build", "GreasyCratez - VST - " + NAME))


if __name__ == "__main__":
    main()
