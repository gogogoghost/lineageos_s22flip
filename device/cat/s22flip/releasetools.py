# SPDX-License-Identifier: Apache-2.0

import common


def _write_boot_metadata(info, target_zip):
    for partition in ("dtbo", "vbmeta_system", "vbmeta"):
        image = partition + ".img"
        contents = target_zip.read("IMAGES/" + image)
        common.ZipWriteStr(info.output_zip, image, contents)
        info.script.WriteRawImage("/" + partition, image)


def FullOTA_InstallEnd(info):
    _write_boot_metadata(info, info.input_zip)


def IncrementalOTA_InstallEnd(info):
    _write_boot_metadata(info, info.target_zip)
