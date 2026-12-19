"""Check the board selector without requiring hardware or installed SDKs."""
import unittest
from unittest.mock import patch

import firmware


class FirmwareTests(unittest.TestCase):
    def test_projects(self):
        firmware.check()

    def test_field_check_only(self):
        self.assertEqual(firmware.command(firmware.TARGETS["collar-xiao"]),
                         ["pio", "run", "-d", "collar/personal-esp32s3",
                          "-e", "personal_compile_check"])

    def test_no_production_fallback(self):
        with patch("firmware.subprocess.run") as run:
            with self.assertRaisesRegex(ValueError, "PCB pending"):
                firmware.build(firmware.TARGETS["collar-production"])
            run.assert_not_called()

    def test_hub_chips(self):
        for name, folder, chip in (("hub-wio", "wio", "esp32s3"),
                                   ("hub-guition-s3", "s3", "esp32s3"),
                                   ("hub-guition-p4", "p4", "esp32p4")):
            self.assertEqual(firmware.command(firmware.TARGETS[name]),
                             ["idf.py", "-C", "hub/esp-idf-" + folder,
                              "-D", "IDF_TARGET=" + chip, "build"])

    def test_root_builds(self):
        for name, env in (("collar-rak", "collar"), ("hub-heltec", "hub"),
                          ("monitor-t190", "sniffer"), ("collar-walter", "walter")):
            self.assertEqual(firmware.command(firmware.TARGETS[name]),
                             ["pio", "run", "-d", ".", "-e", env])


if __name__ == "__main__":
    unittest.main()
