# PlatformIO post-build step: writes .pio/build/cardputer/Cardputer-KVM-launcher.bin, a single image
# (bootloader + partitions + boot_app0 + app) that bmorcelli/Launcher or esptool can flash at 0x0
import os
Import("env")  # noqa: F821  (provided by PlatformIO)


def merge(source, target, env):
    build = env.subst("$BUILD_DIR")
    plat = env.PioPlatform()
    esptool = os.path.join(plat.get_package_dir("tool-esptoolpy"), "esptool.py")
    boot_app0 = os.path.join(plat.get_package_dir("framework-arduinoespressif32"), "tools", "partitions", "boot_app0.bin")
    out = os.path.join(build, "Cardputer-KVM-launcher.bin")
    env.Execute(
        f'"$PYTHONEXE" "{esptool}" --chip esp32s3 merge_bin -o "{out}" --flash_mode dio --flash_size 8MB '
        f'0x0 "{build}/bootloader.bin" 0x8000 "{build}/partitions.bin" 0xe000 "{boot_app0}" 0x10000 "{build}/firmware.bin"'
    )


env.AddPostAction("$BUILD_DIR/firmware.bin", merge)  # noqa: F821
