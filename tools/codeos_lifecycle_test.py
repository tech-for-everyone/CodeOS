#!/usr/bin/env python3
"""Host tests for the CodeOS lifecycle configuration layer.

These exercise the parts that can be wrong without a build: profile defaults,
the CLI > environment > file > profile precedence, schema validation, the TOML
round trip, and the environment handed to run.sh / the installer.
"""

import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import codeos_lifecycle as life  # noqa: E402


class ConfigTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.config_path = os.path.join(self.tmp.name, "codeos.toml")

    def config(self, environ=None, text=None):
        if text is not None:
            with open(self.config_path, "w", encoding="utf-8") as handle:
                handle.write(text)
        return life.Config(path=self.config_path, environ=environ or {})

    def test_desktop_profile_defaults(self):
        cfg = self.config().resolve()
        self.assertEqual(cfg["arch"], "x86_64")
        self.assertEqual(cfg["run.display"], "gui")
        self.assertTrue(cfg["install.data"])
        self.assertEqual(cfg["install.size_mb"], 512)

    def test_minimal_profile_is_small_and_serial(self):
        cfg = self.config({"CODEOS_PROFILE": "minimal"}).resolve()
        self.assertEqual(cfg["run.display"], "serial")
        self.assertFalse(cfg["run.network"])
        self.assertFalse(cfg["install.data"])

    def test_file_overrides_profile(self):
        cfg = self.config(text='profile = "minimal"\n[run]\ndisplay = "gui"\n').resolve()
        self.assertEqual(cfg["profile"], "minimal")
        self.assertEqual(cfg["run.display"], "gui")

    def test_environment_overrides_file(self):
        config = self.config(
            environ={"CODEOS_MEMORY": "3G"},
            text='[run]\nmemory = "8G"\n',
        )
        self.assertEqual(config.resolve()["run.memory"], "3G")

    def test_cli_overrides_environment(self):
        config = self.config(environ={"CODEOS_MEMORY": "3G"})
        self.assertEqual(config.resolve({"run.memory": "5G"})["run.memory"], "5G")

    def test_cli_profile_selects_defaults(self):
        cfg = self.config().resolve({"profile": "server"})
        self.assertEqual(cfg["profile"], "server")
        self.assertEqual(cfg["run.display"], "serial")
        self.assertFalse(cfg["build.ace"])

    def test_unknown_key_is_rejected(self):
        with self.assertRaises(life.ConfigError):
            self.config(text='[run]\nwarp = "9"\n')

    def test_invalid_value_is_rejected(self):
        with self.assertRaises(life.ConfigError):
            self.config(text='[run]\nmemory = "lots"\n')

    def test_custom_profile_requires_explicit_values(self):
        config = self.config({"CODEOS_PROFILE": "custom"})
        with self.assertRaises(life.ConfigError) as caught:
            config.resolve()
        self.assertIn("run.memory", str(caught.exception))

    def test_save_round_trip(self):
        config = self.config()
        config.save({"profile": "developer", "run.memory": "6G"})
        again = life.Config(path=self.config_path, environ={})
        cfg = again.resolve()
        self.assertEqual(cfg["profile"], "developer")
        self.assertEqual(cfg["run.memory"], "6G")
        # Keys not written fall back to the profile.
        self.assertEqual(cfg["run.cpus"], 8)

    def test_run_env_maps_configuration(self):
        cfg = self.config().resolve({
            "run.accel": "tcg",
            "run.network": False,
            "run.usb": False,
            "run.disk": "~/data.img",
        })
        env = life.run_env(cfg)
        self.assertEqual(env["CODEOS_ACCEL"], "tcg")
        self.assertEqual(env["CODEOS_NETWORK"], "0")
        self.assertEqual(env["CODEOS_USB"], "0")
        self.assertEqual(env["CODEOS_DISK"], os.path.expanduser("~/data.img"))

    def test_install_env_maps_configuration(self):
        cfg = self.config().resolve({
            "install.hostname": "lab-box",
            "install.locale": "en_GB",
            "install.data": False,
            "install.boot_timeout": "2",
        })
        env = life._install_env(cfg)
        self.assertEqual(env["CODEOS_HOSTNAME"], "lab-box")
        self.assertEqual(env["CODEOS_LOCALE"], "en_GB")
        self.assertEqual(env["CODEOS_DATA"], "0")
        self.assertEqual(env["CODEOS_BOOT_TIMEOUT"], "2")

    def test_cli_build_overrides_include_profile(self):
        class Args:
            profile = "minimal"
            arch = "arm64"
            jobs = 3
            rust = False
            ace = None

        self.assertEqual(
            life._cli_build_overrides(Args()),
            {"profile": "minimal", "arch": "arm64", "jobs": 3, "build.rust": False},
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
