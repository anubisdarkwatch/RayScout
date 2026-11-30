Import("env")
import os
import subprocess

def merge_factory_bin(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    firmware_bin = str(target[0])
    bootloader_bin = os.path.join(build_dir, "bootloader.bin")
    partitions_bin = os.path.join(build_dir, "partitions.bin")
    framework_dir = env.PioPlatform().get_package_dir("framework-arduinoespressif32")
    boot_app0_bin = os.path.join(framework_dir, "tools", "partitions", "boot_app0.bin")
    out_bin = os.path.join(build_dir, "firmware-factory.bin")

    mcu = env.BoardConfig().get("build.mcu", "esp32p4")
    boot_offset = "0x2000" if mcu == "esp32p4" else "0x0000"

    # Support both PlatformIO classic tool-esptoolpy (esptool.py) and pioarduino esptool binary
    esptool_cmd = None
    for pkg in ("tool-esptoolpy", "tool-esptool"):
        d = env.PioPlatform().get_package_dir(pkg)
        if not d:
            continue
        for cand in ("esptool.py", "esptool.exe", "esptool"):
            p = os.path.join(d, cand)
            if os.path.isfile(p):
                esptool_cmd = [env.subst("$PYTHONEXE"), p] if cand.endswith(".py") else [p]
                break
        if esptool_cmd:
            break
    if not esptool_cmd:
        esptool_cmd = [env.subst("$PYTHONEXE"), "-m", "esptool"]

    merge_sub = "merge-bin" if os.path.basename(esptool_cmd[-1]).startswith("esptool") and not esptool_cmd[-1].endswith(".py") else "merge_bin"
    # esptool v4 & v5 both accept merge_bin or merge-bin; try merge-bin on v5, fallback to merge_bin
    args = [
        "--chip", mcu,
        "merge_bin",
        "-o", out_bin,
        "--flash_mode", "dio",
        "--flash_freq", "80m",
        "--flash_size", "16MB",
        boot_offset, bootloader_bin,
        "0x8000", partitions_bin,
        "0xe000", boot_app0_bin,
        "0x10000", firmware_bin,
    ]
    print(f"[RayScout Tab5] Merging ESP Web Tools factory image ({mcu}, boot={boot_offset}) -> {out_bin}")
    try:
        subprocess.check_call(esptool_cmd + args)
    except subprocess.CalledProcessError:
        args_v5 = [a.replace("merge_bin", "merge-bin").replace("--flash_mode", "--flash-mode").replace("--flash_freq", "--flash-freq").replace("--flash_size", "--flash-size") for a in args]
        subprocess.check_call(esptool_cmd + args_v5)

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_factory_bin)
