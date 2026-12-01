from contextlib import redirect_stdout
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location("datoviz_config_cli", Path(__file__).resolve().parents[2] / "datoviz/cli.py")
cli = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(cli)


class InstalledConfigTests(unittest.TestCase):
    def make_native_install(self, prefix):
        cmake = prefix / "lib/cmake/datoviz"
        cmake.mkdir(parents=True)
        (cmake / "datovizConfig.cmake").write_text("# installed config\n")
        include = prefix / "include"
        include.mkdir()
        (include / "datoviz.h").write_text("/* installed header */\n")
        return cmake

    def query(self, package, prefix, platform, *options):
        output = io.StringIO()
        with patch.object(cli, "_PKG", package), patch.object(cli.sys, "prefix", str(prefix)), patch.object(cli.sys, "platform", platform), patch.object(cli.sys, "argv", ["datoviz-config", *options]), redirect_stdout(output):
            self.assertEqual(cli.main(), 0)
        return output.getvalue().splitlines()

    def test_split_unix_install_reports_native_prefix_and_flags(self):
        with tempfile.TemporaryDirectory() as name:
            prefix = Path(name)
            cmake = self.make_native_install(prefix)
            package = prefix / "lib/python3.13/site-packages/datoviz"
            lines = self.query(package, prefix, "linux", "--prefix", "--cflags", "--libs", "--cmake-dir")
            self.assertEqual(lines, [str(prefix), f"-I{prefix / 'include'}", f"-L{prefix / 'lib'} -ldatoviz -Wl,-rpath,{prefix / 'lib'}", str(cmake)])
            self.assertTrue((Path(lines[-1]) / "datovizConfig.cmake").is_file())

    def test_split_windows_install_uses_library_subtree(self):
        with tempfile.TemporaryDirectory() as name:
            prefix = Path(name)
            cmake = self.make_native_install(prefix / "Library")
            lines = self.query(prefix / "Lib/site-packages/datoviz", prefix, "win32", "--prefix", "--cflags", "--libs", "--cmake-dir")
            self.assertEqual(lines, [str(prefix / "Library"), f"-I{prefix / 'Library/include'}", f"-L{prefix / 'Library/lib'} -ldatoviz", str(cmake)])

    def test_bundled_wheel_wins_over_native_prefix(self):
        with tempfile.TemporaryDirectory() as name:
            prefix = Path(name)
            self.make_native_install(prefix)
            package = prefix / "lib/python3.13/site-packages/datoviz"
            self.make_native_install(package)
            lines = self.query(package, prefix, "linux", "--prefix", "--cflags", "--libs", "--cmake-dir")
            self.assertEqual(lines, [str(package), f"-I{package / 'include'}", f"-L{package} -ldatoviz -Wl,-rpath,{package}", str(package / "lib/cmake/datoviz")])

    def test_incomplete_prefix_does_not_override_package(self):
        with tempfile.TemporaryDirectory() as name:
            prefix = Path(name)
            cmake = self.make_native_install(prefix)
            (prefix / "include/datoviz.h").unlink()
            package = prefix / "site-packages/datoviz"
            self.assertEqual(self.query(package, prefix, "linux", "--prefix"), [str(package)])
