# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ulrich Meine
#
# PlatformIO post-build script: after linking, copy firmware.bin to
#   firmware/VictronGW_v<FW_VERSION>_<env>_<YYYYMMDD-HHMM>.bin
# FW_VERSION is taken from the build flags in platformio.ini.
# The original .pio/build/<env>/firmware.bin stays in place (used by "pio run -t upload").

import os
import shutil
from datetime import datetime

Import("env")  # noqa: F821 - provided by PlatformIO/SCons


def fw_version():
    for d in env.get("CPPDEFINES", []):  # noqa: F821
        if isinstance(d, (tuple, list)) and len(d) == 2 and d[0] == "FW_VERSION":
            return str(d[1]).replace("\\", "").strip('"')
    return "unknown"


def copy_firmware(source, target, env):
    src = str(target[0])
    out_dir = os.path.join(env.subst("$PROJECT_DIR"), "firmware")
    os.makedirs(out_dir, exist_ok=True)
    name = "VictronGW_v%s_%s_%s.bin" % (fw_version(), env.subst("$PIOENV"), datetime.now().strftime("%Y%m%d-%H%M"))
    dst = os.path.join(out_dir, name)
    shutil.copyfile(src, dst)
    print("Firmware copied to firmware/" + name)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", copy_firmware)  # noqa: F821
