Import("env")
import os

def merge_factory_bin(source, target, env):
    board = env.BoardConfig()
    flash_mode = env.subst("${__get_board_flash_mode(__env__)}")
    flash_freq = env.subst("${__get_board_f_image(__env__)}")
    flash_size = board.get("upload.flash_size", "8MB")

    # Collect bootloader, partitions, boot_app0 from PlatformIO FLASH_EXTRA_IMAGES
    flash_images = list(env.get("FLASH_EXTRA_IMAGES", []))
    app_offset = env.subst("$ESP32_APP_OFFSET") or "0x10000"
    app_bin = str(target[0])
    out_bin = os.path.join(env.subst("$BUILD_DIR"), "firmware-factory.bin")

    cmd_parts = [
        '"$PYTHONEXE"',
        '"$OBJCOPY"',
        "--chip", "esp32s3",
        "merge_bin",
        "-o", f'"{out_bin}"',
        "--flash_mode", flash_mode,
        "--flash_freq", flash_freq,
        "--flash_size", flash_size,
    ]
    for offset, img_path in flash_images:
        cmd_parts.extend([str(offset), f'"{env.subst(str(img_path))}"'])
    cmd_parts.extend([app_offset, f'"{app_bin}"'])

    cmd = " ".join(cmd_parts)
    print(f"[RayScout] Merging ESP Web Tools factory image -> {out_bin}")
    rc = env.Execute(cmd)
    if rc != 0:
        raise RuntimeError(f"esptool merge_bin failed with exit code {rc}")

env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_factory_bin)
