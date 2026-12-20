import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which("just"), "requires just")
class ExampleBuildTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        shutil.copytree(ROOT / "justfiles", self.root / "justfiles")
        # Run the real example recipes, recording each build instead of invoking CMake.
        (self.root / "justfile").write_text(
            "set allow-duplicate-recipes\n"
            + (ROOT / "justfile").read_text()
            + '\nbuild release="Debug":\n    @echo "{{release}}" >> builds\n'
        )
        self.cache = self.root / "build/CMakeCache.txt"

    def builds(self, *args):
        log = self.root / "builds"
        log.write_text("")
        subprocess.run(
            ["just", *args],
            cwd=self.root,
            check=True,
            stderr=subprocess.PIPE,
            text=True,
            env={**os.environ, "PYTHON": "true"},
        )
        return log.read_text().splitlines()

    def test_examples_use_cached_type_or_debug(self):
        self.assertEqual(self.builds("examples"), ["Debug"])
        self.cache.parent.mkdir()
        self.cache.write_text("OTHER:STRING=Release\n")
        self.assertEqual(self.builds("examples"), ["Debug"])
        for value in ("", "Debug", "Release", "RelWithDebInfo", "MinSizeRel"):
            with self.subTest(value=value):
                self.cache.write_bytes(f"CMAKE_BUILD_TYPE:STRING={value}\r\n".encode())
                self.assertEqual(self.builds("examples"), [value or "Debug"])

    def test_rejects_shell_expressions_before_building(self):
        self.cache.parent.mkdir()
        self.cache.write_text("CMAKE_BUILD_TYPE:STRING=$(echo Release)\n")
        with self.assertRaises(subprocess.CalledProcessError) as error:
            self.builds("examples")
        self.assertIn("Invalid CMAKE_BUILD_TYPE", error.exception.stderr)
        self.assertEqual((self.root / "builds").read_text(), "")

    def test_example_entry_points(self):
        exe = self.root / "build/examples/c/visuals/mesh"
        exe.parent.mkdir(parents=True)
        exe.write_text("#!/usr/bin/env bash\nexit 0\n")
        exe.chmod(0o755)
        self.cache.write_text("CMAKE_BUILD_TYPE:STRING=Release\n")
        self.assertEqual(self.builds("example-c", "visuals/mesh"), ["Release"])
        self.assertEqual(self.builds("examples-run"), ["Release"])
        self.assertEqual(self.builds("review"), ["Release"])
        self.assertEqual(self.builds("review", "batch", "--code"), [])

    def test_listing_never_builds(self):
        for command in ("examples", "examples-run", "review"):
            self.assertEqual(self.builds(command, "--list"), [])
        self.assertEqual(self.builds("review", "batch", "--list"), [])
        self.assertEqual(self.builds("examples", "--list", "--strict"), [])
        self.assertFalse(self.cache.exists())

    def test_gallery_and_course_keep_configured_build(self):
        self.cache.parent.mkdir()
        self.cache.write_text("CMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n")
        tools = self.root / "tools"
        tools.mkdir()
        for script in ("capture_gallery.py", "run_vulkan_course.py"):
            (tools / script).write_text("pass\n")
        for command in ("capture-gallery", "gallery-capture", "vulkan-course-smoke"):
            with self.subTest(command=command):
                self.assertEqual(self.builds(command), ["RelWithDebInfo"])
