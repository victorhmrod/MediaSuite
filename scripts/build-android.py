"""Builds the Android APK (arm64) of Media Suite.

    python scripts/build-android.py

Needs Qt 6.7 for android_arm64_v8a and for the desktop, the Android SDK (platform 36, build-tools 36),
NDK r27, JDK 17, Gradle 8.13, CMake and Ninja. The environment variables below override the locations.
It also needs Git for Windows, whose shell runs the makefile of 7-Zip.
The first run downloads the third-party components listed in COMPONENTS, checks their SHA-256 and builds
7-Zip, qpdf and the 3D converter, which takes a few minutes.
"""
import hashlib
import io
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

REPO = Path(__file__).resolve().parent.parent
ABI = "arm64-v8a"


def location(name, default):
    return Path(os.environ.get(name, default))


QT = location("MEDIA_SUITE_QT_ANDROID", "D:/Qt/6.7.3/android_arm64_v8a")
QT_HOST = location("LOCALFLIX_QT_DIR", "D:/Qt/6.7.3/msvc2019_64")
SDK = location("ANDROID_SDK_ROOT", "D:/Android/Sdk")
NDK = location("ANDROID_NDK_ROOT", "C:/Program Files (x86)/Android/AndroidNDK/android-ndk-r27c")
JDK = location("MEDIA_SUITE_JDK17", "C:/Program Files/Eclipse Adoptium/jdk-17.0.20.101-hotspot")
GRADLE = location("MEDIA_SUITE_GRADLE", "D:/Android/gradle/gradle-8.13")
WORK = location("MEDIA_SUITE_ANDROID_WORK", "D:/Android/media-suite")
# media-suite.p12 and password.txt. Installed copies only accept updates signed with this same key.
SIGNING = location("MEDIA_SUITE_SIGNING", Path.home() / "MediaSuite-signing")

MAVEN = "https://repo1.maven.org/maven2/io/github/junkfood02/youtubedl-android"
OPENSSL = "https://raw.githubusercontent.com/KDAB/android_openssl/b71f1470962019bd89534a2919f5925f93bc5779/ssl_3/arm64-v8a"
COMPONENTS = {
    # libmpv and its FFmpeg libraries, for playback.
    "mpv-android.apk": ("https://github.com/mpv-android/mpv-android/releases/download/2026-09-17/app-default-arm64-v8a-release.apk",
                        "0b0e0a534dd6b8d2b117f06952e0600064ad97702e48bff02543e3e32107803d"),
    # Python and QuickJS, for yt-dlp.
    "youtubedl-library.aar": (f"{MAVEN}/library/0.18.1/library-0.18.1.aar", "579b5fb480892b1abc2b218c2089699d52759cc8d7ba256bf876453f0365faef"),
    # The ffmpeg and ffprobe programs.
    "youtubedl-ffmpeg.aar": (f"{MAVEN}/ffmpeg/0.18.1/ffmpeg-0.18.1.aar", "0a87ffa6cf912b0fe76c1a99b9107f543ee2f247935fae2c71f0822eb7bc5f49"),
    "yt-dlp.zip": ("https://github.com/yt-dlp/yt-dlp/releases/download/2026.12.12/yt-dlp", "64dc23fcd1838b1c085d20b4e60c63add7d8847f93348f58f28dc91ddf9a07cf"),
    # LibreOffice Viewer, for its document engine.
    "libreoffice-android.apk": ("https://f-droid.org/repo/org.documentfoundation.libreoffice_135.apk",
                                "e921bfb14170824572eb1e33643538803681226427948c245084f5e6356c3775"),
    # Sources of the programs built here: 7z, qpdf (with libjpeg-turbo) and the 3D converter (Assimp, meshoptimizer).
    "7zip-src.tar.xz": ("https://github.com/ip7z/7zip/releases/download/26.06/7z2606-src.tar.xz",
                        "a4e374c8f864f51df48c2cfd0e1413ec3b2ea030deae852d6a655402ebb61ac4"),
    "libjpeg-turbo-src.tar.gz": ("https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.2/libjpeg-turbo-3.2.2.tar.gz",
                                 "6d47c2b56790451c118a7a5d6a905c7a0f0ca51ba7adeaf5321f576d95ed385a"),
    "qpdf-src.tar.gz": ("https://github.com/qpdf/qpdf/releases/download/v12.4.4/qpdf-12.4.4.tar.gz",
                        "a01a144904e591f075ffb9e9e559efb52996279badd88ac46d662d3bbc5e36ef"),
    "assimp-src.tar.gz": ("https://github.com/assimp/assimp/archive/refs/tags/v6.0.6.tar.gz",
                          "5f7ed412b76575621df0525a762b31da5874afff352b3a890c6308db4ac7204c"),
    "meshoptimizer-src.tar.gz": ("https://github.com/zeux/meshoptimizer/releases/download/v1.3/meshoptimizer-1.3.tar.gz",
                                 "d50a0b5e1323ba4379cdb32f89436c20652b7393445f8e18c88ae64445b67b77"),
    # HTTPS for Qt.
    "libcrypto_3.so": (f"{OPENSSL}/libcrypto_3.so", "1e6c12ae0c2dadfe9d178d7f80f0ab248a1877a234066098bf5594e5205e5740"),
    "libssl_3.so": (f"{OPENSSL}/libssl_3.so", "01d2bd0baac626efd3309f35f99c4b826dd9b885a7e4d14d5b12b3603d3a407f"),
}
MPV_LIBRARIES = ("mpv", "avcodec", "avdevice", "avfilter", "avformat", "avutil", "swresample", "swscale", "c++_shared")
# Placeholders in the FFmpeg package for libraries that Android itself provides.
SYSTEM_LIBRARIES = {"libandroid.so", "libmediandk.so"}


def fetch(name):
    url, expected = COMPONENTS[name]
    path = WORK / "deps" / name
    if not path.exists():
        print(f"Downloading {name}", flush=True)
        path.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(url) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != expected:
            sys.exit(f"The SHA-256 of {name} does not match. It was not saved.")
        path.write_bytes(data)
    if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
        sys.exit(f"The SHA-256 of {path} does not match.")
    return path


def needed(data):
    readelf = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe"
    probe = WORK / "probe.so"
    probe.write_bytes(data)
    output = subprocess.run([readelf, "-d", probe], capture_output=True, text=True, check=True).stdout
    probe.unlink()
    return re.findall(r"NEEDED.*\[(.*)\]", output)


class Prefix:
    """A Termux-style usr/ tree in a ZIP whose symbolic links Android's ZIP reader would lose."""

    def __init__(self, data):
        self.files, self.links = {}, {}
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            for item in archive.infolist():
                if not item.is_dir():
                    (self.links if stat.S_ISLNK(item.external_attr >> 16) else self.files)[item.filename] = archive.read(item)

    def library(self, name):
        path = f"usr/lib/{name}"
        while path in self.links:
            path = os.path.normpath(PurePosixPath(path).parent / self.links[path].decode()).replace("\\", "/")
        return self.files.get(path)


def make_tools(assets, native):
    """Writes the programs into the native libraries and everything they load into assets/tools.zip."""
    python_package = zipfile.ZipFile(fetch("youtubedl-library.aar"))
    ffmpeg_package = zipfile.ZipFile(fetch("youtubedl-ffmpeg.aar"))
    programs = {n: python_package.read(f"jni/{ABI}/lib{n}.so") for n in ("python", "qjs")}
    programs |= {n: ffmpeg_package.read(f"jni/{ABI}/lib{n}.so") for n in ("ffmpeg", "ffprobe")}
    for name, data in programs.items():
        (native / f"lib{name}.so").write_bytes(data)
    prefixes = [Prefix(python_package.read(f"jni/{ABI}/libpython.zip.so")), Prefix(ffmpeg_package.read(f"jni/{ABI}/libffmpeg.zip.so"))]

    contents = {}
    pending = [library for data in programs.values() for library in needed(data)]
    for path, data in prefixes[0].files.items():
        if not path.startswith("usr/lib/python3.12/") or re.search(r"/(test|tests|idlelib|tkinter|turtledemo|ensurepip|__pycache__)/|/config-3", path):
            continue
        contents[path.removeprefix("usr/")] = data
        if path.endswith(".so"):
            pending += needed(data)
    while pending:
        name = pending.pop()
        if f"lib/{name}" in contents or name in SYSTEM_LIBRARIES:
            continue
        data = (native / name).read_bytes() if name == "libc++_shared.so" else next((d for p in prefixes if (d := p.library(name))), None)
        if data is None:
            if name not in ("libc.so", "libm.so", "libdl.so", "liblog.so"):
                sys.exit(f"{name} is needed but is in none of the packages.")
            continue
        contents[f"lib/{name}"] = data
        pending += needed(data)
    contents["cert.pem"] = prefixes[0].files["usr/etc/tls/cert.pem"]
    contents["yt-dlp.zip"] = fetch("yt-dlp.zip").read_bytes()
    for script in ("download_worker.py", "android_tools.py"):
        contents[script] = (REPO / "suite" / script).read_bytes()

    digest = hashlib.sha256()
    with zipfile.ZipFile(assets / "tools.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(contents):
            digest.update(path.encode() + b"\0" + hashlib.sha256(contents[path]).digest())
            archive.writestr(zipfile.ZipInfo(path), contents[path], zipfile.ZIP_DEFLATED)
    (assets / "tools.sha256").write_text(digest.hexdigest())


def run(*command, **options):
    print(">", *command, flush=True)
    subprocess.run([str(c) for c in command], check=True, **options)


def find_ninja():
    found = shutil.which("ninja")
    if found:
        return found
    for root in ("C:/Program Files/Microsoft Visual Studio", "C:/Program Files (x86)/Microsoft Visual Studio"):
        for path in Path(root).glob("*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe"):
            return str(path)
    sys.exit("Ninja was not found.")


def ndk_without_spaces():
    """CMake shortens paths with spaces to names like CLANG_~1.EXE, and clang++ then links as plain clang."""
    if " " not in str(NDK):
        return NDK
    link = WORK / "ndk"
    if not link.exists():
        subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(NDK)], check=True)
    return link


def source(name):
    """Unpacks a source archive once and returns the folder with its files."""
    target = WORK / "sources" / name
    if not (target / ".complete").exists():
        shutil.rmtree(target, ignore_errors=True)
        target.mkdir(parents=True)
        with tarfile.open(fetch(f"{name}-src.tar.xz" if name == "7zip" else f"{name}-src.tar.gz")) as archive:
            # The test models of Assimp have paths too long for Windows.
            archive.extractall(target, [m for m in archive if not re.match(r"assimp-[^/]+/(test|doc|samples)/", m.name)], filter="data")
        (target / ".complete").touch()
    folders = [p for p in target.iterdir() if p.is_dir()]
    return folders[0] if len(folders) == 1 else target


def build_programs(native, ndk):
    """Builds 7z, qpdf and the 3D converter, or takes them from an earlier run with the same sources."""
    ours = sorted((REPO / "android/tools").iterdir())
    recipe = Path(__file__).read_bytes() + b"".join(p.read_bytes() for p in ours)
    output = WORK / "programs" / hashlib.sha256(recipe).hexdigest()[:16]
    names = ("7z", "qpdf", "model3d")
    if not all((output / f"lib{n}.so").exists() for n in names):
        shutil.rmtree(output, ignore_errors=True)
        output.mkdir(parents=True)
        work = WORK / "programs-build"
        compilers = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin"
        jobs = str(os.cpu_count())

        def cmake(name, folder, *options, target):
            run("cmake", "-S", folder, "-B", work / name, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={find_ninja()}", "-DCMAKE_BUILD_TYPE=Release",
                f"-DCMAKE_TOOLCHAIN_FILE={(ndk / 'build/cmake/android.toolchain.cmake').as_posix()}", f"-DANDROID_ABI={ABI}",
                "-DANDROID_PLATFORM=android-26", "-DANDROID_STL=c++_static", *options)
            run("cmake", "--build", work / name, "--target", target)

        shell = next((p for p in (Path(shutil.which("git") or "C:/Program Files/Git/cmd/git.exe").parents[1] / "usr/bin/sh.exe",
                                  Path("C:/Program Files/Git/usr/bin/sh.exe")) if p.exists()), None) or sys.exit("Git for Windows was not found.")
        # make splits commands at spaces.
        shell = subprocess.run(["cmd", "/c", f'for %I in ("{shell}") do @echo %~sI'], capture_output=True, text=True, check=True).stdout.strip().replace("\\", "/")
        (work / "7z").mkdir(parents=True, exist_ok=True)
        environment = os.environ | {"PATH": os.pathsep.join([str(ndk / "prebuilt/windows-x86_64/bin"), str(compilers), str(Path(shell).parent), os.environ["PATH"]])}
        run(ndk / "prebuilt/windows-x86_64/bin/make.exe", "-j", jobs, "-f", "../../cmpl_clang_arm64.mak", "IS_MINGW=",
            "CC=clang --target=aarch64-linux-android26", "CXX=clang++ --target=aarch64-linux-android26", "LIB2=-ldl",
            "LDFLAGS_STATIC_2=-static-libstdc++ -pie", "CFLAGS_WARN_WALL=-Wno-everything", f"O={(work / '7z').as_posix()}", f"SHELL={shell}",
            cwd=source("7zip") / "CPP/7zip/Bundles/Alone2", env=environment)

        prefix = work / "prefix"
        cmake("jpeg", source("libjpeg-turbo"), f"-DCMAKE_INSTALL_PREFIX={prefix.as_posix()}", "-DENABLE_SHARED=OFF", "-DWITH_TURBOJPEG=OFF",
              "-DWITH_TOOLS=OFF", "-DWITH_TESTS=OFF", target="install")
        cmake("qpdf", source("qpdf"), "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_DOC=OFF", "-DINSTALL_EXAMPLES=OFF", "-DUSE_IMPLICIT_CRYPTO=OFF",
              "-DREQUIRE_CRYPTO_NATIVE=ON", f"-DCMAKE_FIND_ROOT_PATH={prefix.as_posix()}", f"-DLIBJPEG_H_PATH={(prefix / 'include').as_posix()}",
              f"-DLIBJPEG_LIB_PATH={(prefix / 'lib/libjpeg.a').as_posix()}", target="qpdf")
        cmake("model3d", REPO / "android/tools", f"-DASSIMP_DIR={source('assimp').as_posix()}",
              f"-DMESHOPTIMIZER_DIR={source('meshoptimizer').as_posix()}", target="model3d")
        for name, program in zip(names, (work / "7z/7zz", work / "qpdf/qpdf/qpdf", work / "model3d/model3d")):
            run(compilers / "llvm-strip.exe", "-o", output / f"lib{name}.so", program)
    for name in names:
        shutil.copy2(output / f"lib{name}.so", native)


def add_libreoffice(assets, native):
    """The engine reads its files from assets/ of the application it runs in."""
    with zipfile.ZipFile(fetch("libreoffice-android.apk")) as archive:
        for name in archive.namelist():
            if name.startswith(f"lib/{ABI}/"):
                library = native / PurePosixPath(name).name
                # libc++_shared.so comes with libmpv too, in a version that has everything this one has.
                if not library.exists():
                    library.write_bytes(archive.read(name))
            elif name.startswith(("assets/program/", "assets/share/", "assets/unpack/")):
                archive.extract(name, assets.parent)


def main():
    if not (SIGNING / "media-suite.p12").is_file():
        sys.exit(f"The signing key was not found in {SIGNING}.")
    libraries = WORK / "mpv"
    libraries.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(fetch("mpv-android.apk")) as archive:
        for name in MPV_LIBRARIES:
            (libraries / f"lib{name}.so").write_bytes(archive.read(f"lib/{ABI}/lib{name}.so"))

    ndk = ndk_without_spaces()
    build = WORK / "build"
    package = build / "android-build"
    environment = os.environ | {"JAVA_HOME": str(JDK), "ANDROID_SDK_ROOT": str(SDK), "GRADLE_USER_HOME": str(WORK / "gradle-home")}
    run("cmake", "-S", REPO, "-B", build, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={find_ninja()}", "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_TOOLCHAIN_FILE={(QT / 'lib/cmake/Qt6/qt.toolchain.cmake').as_posix()}", f"-DQT_HOST_PATH={QT_HOST.as_posix()}",
        f"-DANDROID_SDK_ROOT={SDK.as_posix()}", f"-DANDROID_NDK_ROOT={ndk.as_posix()}", f"-DANDROID_NDK={ndk.as_posix()}",
        f"-DANDROID_ABI={ABI}", "-DANDROID_PLATFORM=android-26", f"-DMEDIA_SUITE_ANDROID_LIBS={libraries.as_posix()}", env=environment)
    run("cmake", "--build", build, "--target", "MediaSuite", env=environment)

    # androiddeployqt lays out the Gradle project; the libraries are added before Gradle packages it.
    native = package / "libs" / ABI
    shutil.rmtree(package / "libs", ignore_errors=True)
    native.mkdir(parents=True)
    shutil.copy2(next(build.rglob(f"libMediaSuite_{ABI}.so")), native)
    run(QT_HOST / "bin/androiddeployqt.exe", "--input", build / "android-MediaSuite-deployment-settings.json", "--output", package,
        "--android-platform", "android-36", "--jdk", JDK, "--aux-mode", env=environment)
    for library in libraries.iterdir():
        shutil.copy2(library, native)
    for name in ("libcrypto_3.so", "libssl_3.so"):
        shutil.copy2(fetch(name), native)
    assets = package / "assets"
    shutil.rmtree(assets, ignore_errors=True)
    assets.mkdir()
    make_tools(assets, native)
    build_programs(native, ndk)
    add_libreoffice(assets, native)
    licenses = assets / "licenses"
    licenses.mkdir(parents=True, exist_ok=True)
    for name, source in {"LICENSE-AGPL.txt": "LICENSE", "LICENSE-LocalFlix.txt": "suite/vendor/localflix/LICENSE",
                         "LICENSE-MagnifyFactory.txt": "suite/vendor/magnify/LICENSE", "THIRD_PARTY_NOTICES.md": "THIRD_PARTY_NOTICES.md"}.items():
        shutil.copyfile(REPO / source, licenses / name)

    # What androiddeployqt adds itself only when it also runs Gradle, with a version too old for SDK 36.
    version = re.search(r"project\(MediaSuite VERSION ([\d.]+)", (REPO / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
    major, minor, patch = map(int, version.split("."))
    shutil.copytree(REPO / "android", package, dirs_exist_ok=True)
    manifest = (REPO / "android/AndroidManifest.xml").read_text(encoding="utf-8")
    for name, value in {"VERSION_CODE": str(major * 10000 + minor * 100 + patch), "VERSION_NAME": version,
                        "APP_LIB_NAME": "MediaSuite", "APP_ARGUMENTS": ""}.items():
        manifest = manifest.replace(f"-- %%INSERT_{name}%% --", value)
    (package / "AndroidManifest.xml").write_text(manifest, encoding="utf-8")
    properties = {"org.gradle.jvmargs": "-Xmx2500m -Dfile.encoding=UTF-8", "android.useAndroidX": "true",
                  "androidPackageName": "io.github.victorhmrod.mediasuite", "androidCompileSdkVersion": "android-36",
                  "androidBuildToolsVersion": "36.0.0", "androidNdkVersion": re.search(r"Pkg.Revision = (\S+)", (NDK / "source.properties").read_text())[1],
                  "qtAndroidDir": (QT / "src/android/java").as_posix(), "qtMinSdkVersion": "26", "qtTargetSdkVersion": "34", "qtTargetAbiList": ABI}
    (package / "gradle.properties").write_text("".join(f"{k}={v}\n" for k, v in properties.items()))

    # Updating an old APK in place leaves gaps where its replaced files were.
    shutil.rmtree(package / "build/outputs/apk", ignore_errors=True)
    run(GRADLE / "bin/gradle.bat", "--no-daemon", "assembleRelease", cwd=package, env=environment)
    result = REPO / "dist" / f"MediaSuite-{version}-android-arm64.apk"
    result.parent.mkdir(exist_ok=True)
    unsigned = next((package / "build/outputs/apk/release").glob("*.apk"))
    aligned = unsigned.with_name("aligned.apk")
    tools = SDK / "build-tools/36.0.0"
    run(tools / "zipalign.exe", "-P", "16", "4", unsigned, aligned)
    run(tools / "apksigner.bat", "sign", "--ks", SIGNING / "media-suite.p12", "--ks-pass", f"file:{SIGNING / 'password.txt'}",
        "--v4-signing-enabled", "false", "--out", result, aligned, env=environment)
    print(f"{result} ({result.stat().st_size / 1e6:.0f} MB)")


if __name__ == "__main__":
    main()
