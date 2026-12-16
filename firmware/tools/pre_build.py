# PlatformIO pre-build step: embeds web/index.html (with PiKVM's key table) into src/webpage.h
import os, subprocess, sys
Import("env")  # noqa: F821  (provided by PlatformIO)
root = env.subst("$PROJECT_DIR")  # noqa: F821
subprocess.check_call([sys.executable, os.path.join(root, "tools", "genpage.py"), os.path.join(root, "tools", "keymap.csv")])
