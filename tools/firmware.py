"""List, inspect and build BluePaws firmware. Never selects a serial port."""
import argparse
import configparser
import os
from pathlib import Path
import shutil
import subprocess
import sys
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]


class Target(NamedTuple):
    role: str
    board: str
    project: str
    env: str = ""
    chip: str = ""


TARGETS = {
    "hub-wio": Target("canonical", "Wio Tracker L2 Pro", "hub/esp-idf-wio", chip="esp32s3"),
    "collar-xiao": Target("field/check", "XIAO ESP32-S3 + Wio SX1262 B2B", "collar/personal-esp32s3", "personal_compile_check"),
    "collar-production": Target("planned", "nRF52840 + SX1262 + GM02SP", ""),
    "collar-rak": Target("testbed", "RAK4631 Nordic", ".", "collar"),
    "collar-walter": Target("testbed", "Walter LTE/GNSS", ".", "walter"),
    "hub-heltec": Target("prototype", "Heltec Wireless Tracker V2", ".", "hub"),
    "hub-guition-s3": Target("reference", "GUITION JC3248W535C", "hub/esp-idf-s3", chip="esp32s3"),
    "hub-guition-p4": Target("reference", "GUITION ESP32-P4", "hub/esp-idf-p4", chip="esp32p4"),
    "monitor-t190": Target("diagnostic", "Heltec Vision Master T190", ".", "sniffer"),
}


def command(target):
    if not target.project:
        raise ValueError("Production PCB pending. No verified board definition or firmware image.")
    if target.env:
        return ["pio", "run", "-d", target.project, "-e", target.env]
    return ["idf.py", "-C", target.project, "-D", "IDF_TARGET=" + target.chip, "build"]


def check():
    mapped = set()
    for name, target in TARGETS.items():
        if not target.project:
            continue
        folder = ROOT / target.project
        if target.env:
            config = configparser.ConfigParser(interpolation=None)
            config.read(folder / "platformio.ini", encoding="utf-8-sig")
            if "env:" + target.env not in config:
                raise ValueError(f"{name}: missing PlatformIO environment {target.env}")
            if folder == ROOT:
                mapped.add(target.env)
            elif "env:personal_collar" not in config:
                raise ValueError("Missing live XIAO environment")
        else:
            for path in ("main/CMakeLists.txt", "CMakeLists.txt"):
                if not (folder / path).is_file():
                    raise ValueError(f"{name}: missing {path}")
            if f'CONFIG_IDF_TARGET="{target.chip}"' not in (folder / "sdkconfig.defaults").read_text() and \
                    f"set(IDF_TARGET {target.chip})" not in (folder / "CMakeLists.txt").read_text():
                raise ValueError(f"{name}: verify IDF chip selection")
    root = configparser.ConfigParser(interpolation=None)
    root.read(ROOT / "platformio.ini", encoding="utf-8-sig")
    envs = {s[4:] for s in root.sections() if s.startswith("env:")}
    if mapped != envs:
        raise ValueError(f"Unmapped root environments: {sorted(envs - mapped)}")
    print("Firmware target paths and environments verified.")


def build(target):
    cmd = command(target)
    env = os.environ.copy()
    if target.env:
        local = Path.home() / ".platformio/penv" / ("Scripts/pio.exe" if os.name == "nt" else "bin/pio")
        cmd[0] = shutil.which("pio") or str(local)
    else:
        if not env.get("IDF_PATH"):
            raise ValueError("Open an ESP-IDF 5.5.4 shell first.")
        python = Path(env.get("IDF_PYTHON_ENV_PATH", "")) / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
        cmd[:1] = [str(python) if python.is_file() else sys.executable,
                   str(Path(env["IDF_PATH"]) / "tools/idf.py")]
    return subprocess.run(cmd, cwd=ROOT, env=env).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["list", "check", "build"], nargs="?", default="list")
    parser.add_argument("target", choices=TARGETS, nargs="?")
    args = parser.parse_args()
    if (args.action == "build") != bool(args.target):
        parser.error("Only build takes a target. Example: build hub-wio")
    try:
        if args.action == "check":
            check()
        elif args.action == "build":
            target = TARGETS[args.target]
            print(target.board, "-", target.role, flush=True)
            return build(target)
        else:
            for name, target in TARGETS.items():
                print(f"{name:20} {target.role:12} {target.board}")
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    sys.exit(main())
