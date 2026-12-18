"""Exercise Windows SDK discovery on any host; this does not test Windows linking.

Uses a native C++ compiler for CMake's header check and a tiny runtime-copy probe.
The fixture DLL/import libraries contain markers, not executable Windows code.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


VERSIONS = {"avformat": 63, "avcodec": 63, "avutil": 61, "swscale": 10, "swresample": 7}
PROJECT = """cmake_minimum_required(VERSION 3.19)
project(FFmpegDiscoveryProbe LANGUAGES CXX)
# Exercise the Windows discovery branch with the host compiler, after detection.
set(WIN32 TRUE)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_CXX_COMPILER_ARCHITECTURE_ID x64)
set(CMAKE_SIZEOF_VOID_P ${PROBE_POINTER_SIZE})
set(MINGW ${PROBE_MINGW})
include(cmake/FindFFmpeg.cmake)
file(WRITE "${CMAKE_BINARY_DIR}/sdk.txt" "${FFMPEG_DIR}")
foreach(lib avformat avcodec avutil swscale swresample)
    get_target_property(implib FFmpeg::${lib} IMPORTED_IMPLIB)
    get_target_property(dll FFmpeg::${lib} IMPORTED_LOCATION)
    file(WRITE "${CMAKE_BINARY_DIR}/${lib}.txt" "${implib}\\n${dll}\\n")
endforeach()
add_executable(runtime_probe main.cpp)
set_target_properties(runtime_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime with spaces")
tvmc_copy_ffmpeg_runtime(runtime_probe)
"""


class WindowsFFmpegTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="tvmc ffmpeg ")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "checkout" / "TVMC"
        (self.source / "cmake").mkdir(parents=True)
        for name in ("FindFFmpeg.cmake", "FindFFmpegWindows.cmake"):
            shutil.copyfile(Path(__file__).resolve().parents[1] / "cmake" / name,
                            self.source / "cmake" / name)
        (self.source / "CMakeLists.txt").write_text(PROJECT)
        (self.source / "main.cpp").write_text("int main() { return 0; }\n")
        self.sdk = self.source / "third_party" / "ffmpeg" / "windows-x64"
        self.make_sdk(self.sdk)
        self.env = os.environ.copy()
        self.env.pop("FFMPEG_DIR", None)
        self.env.pop("CMAKE_PREFIX_PATH", None)

    def make_sdk(self, root):
        for lib, version in VERSIONS.items():
            inc = root / "include" / ("lib" + lib)
            inc.mkdir(parents=True)
            (inc / (lib + ".h")).write_text("// fixture\n")
            header = "version.h" if lib == "avutil" else "version_major.h"
            (inc / header).write_text(f"#define LIB{lib.upper()}_VERSION_MAJOR {version}\n")
            for name in (f"lib/{lib}.lib", f"lib/lib{lib}.dll.a", f"bin/{lib}-{version}.dll"):
                path = root / name
                path.parent.mkdir(exist_ok=True)
                path.write_text(name)
        (root / "bin" / "extra.dll").write_text("indirect dependency")

    def run_command(self, args, success=True):
        result = subprocess.run(args, env=self.env, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if success:
            self.assertEqual(result.returncode, 0, result.stdout)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout)
        return result.stdout

    def configure(self, *args, success=True, build="build"):
        return self.run_command([CMAKE, "-S", str(self.source), "-B", str(self.root / build),
                                 "-DPROBE_POINTER_SIZE=8", "-DPROBE_MINGW=OFF", *args], success)

    def test_bundled_sdk_and_indirect_runtime_copy(self):
        self.configure()
        self.assertEqual((self.root / "build/sdk.txt").read_text(), self.sdk.as_posix())
        for lib, version in VERSIONS.items():
            result = (self.root / "build" / (lib + ".txt")).read_text()
            self.assertIn(f"/{lib}.lib\n", result)
            self.assertIn(f"/{lib}-{version}.dll\n", result)
        self.run_command([CMAKE, "--build", str(self.root / "build"), "--target", "runtime_probe"])
        for dll in (self.sdk / "bin").glob("*.dll"):
            self.assertEqual(dll.read_bytes(),
                             (self.root / "build/runtime with spaces" / dll.name).read_bytes())

    def test_mingw_import_libraries(self):
        self.configure("-DPROBE_MINGW=ON")
        for lib in VERSIONS:
            self.assertIn(f"/lib{lib}.dll.a\n", (self.root / "build" / (lib + ".txt")).read_text())

    def test_explicit_and_environment_override_bundled_sdk(self):
        external = self.root / "external sdk"
        self.make_sdk(external)
        self.env["FFMPEG_DIR"] = str(external)
        self.configure(build="environment")
        self.assertEqual((self.root / "environment/sdk.txt").read_text(), external.as_posix())
        self.configure(f"-DFFMPEG_DIR={self.sdk}", build="explicit")
        self.assertEqual((self.root / "explicit/sdk.txt").read_text(), self.sdk.as_posix())

    def test_system_prefix_fallback(self):
        external = self.root / "system prefix"
        shutil.move(self.sdk, external)
        self.configure(f"-DCMAKE_PREFIX_PATH={external}")
        self.assertEqual((self.root / "build/sdk.txt").read_text(), external.as_posix())

    def test_missing_sdk_files_fail_during_configuration(self):
        for name in ("include/libavformat/avformat.h", "lib/avcodec.lib", "bin/avutil-61.dll"):
            with self.subTest(name=name):
                path = self.sdk / name
                content = path.read_bytes()
                path.unlink()
                output = self.configure(success=False)
                self.assertIn("missing", output)
                path.write_bytes(content)

    def test_reconfiguration_rechecks_version(self):
        self.configure()
        header = self.sdk / "include/libavformat/version_major.h"
        header.write_text("#define LIBAVFORMAT_VERSION_MAJOR 62\n")
        shutil.copyfile(self.sdk / "bin/avformat-63.dll", self.sdk / "bin/avformat-62.dll")
        output = self.configure(success=False)
        self.assertIn("requires FFmpeg 9", output)

    def test_wrong_bundled_architecture_fails(self):
        output = self.configure("-DPROBE_POINTER_SIZE=4", success=False)
        self.assertIn("Windows x64", output)

    def test_actual_sdk_headers_and_import_paths(self):
        if SDK is None:
            self.skipTest("Pass --sdk to check an actual Windows SDK")
        for mingw in ("OFF", "ON"):
            with self.subTest(mingw=mingw):
                self.configure(f"-DFFMPEG_DIR={SDK}", f"-DPROBE_MINGW={mingw}", build=mingw)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--sdk", type=Path)
    options, unittest_args = parser.parse_known_args()
    CMAKE = options.cmake
    SDK = options.sdk.resolve() if options.sdk else None
    unittest.main(argv=[__file__, *unittest_args])
