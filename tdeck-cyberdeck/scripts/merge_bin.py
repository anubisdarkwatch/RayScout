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
    esptool_dir = env.PioPlatform().get_package_dir("tool-esptoolpy")
    esptool_py = os.path.join(esptool_dir, "esptool.py")
    out_bin = os.path.join(build_dir, "firmware-factory.bin")

    cmd = [
        env.subst("$PYTHONEXE"), esptool_py,
        "--chip", "esp32s3",
        "merge_bin",
        "-o", out_bin,
        "--flash_mode", "qio",
        "--flash_freq", "80m",
        "--flash_size", "16MB",
        "0x0000", bootloader_bin,
        "0x8000", partitions_bin,
        "0xe000", boot_app0_bin,
        "0x10000", firmware_bin,
    ]
    print(f"[RayScout T-Deck] Merging ESP Web Tools factory image -> {out_bin}")
    subprocess.check_call(cmd)

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_factory_bin)
