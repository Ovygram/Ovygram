# Ovygram

**Telegram Desktop, extensible with Python.**

Ovygram is an unofficial Telegram Desktop fork with an embedded Python runtime and a Desktop Plugin SDK. Plugins integrate directly with the client. You can write, install, and update them without rebuilding Ovygram.

[**Download Ovygram**](https://github.com/Ovygram/Ovygram/releases) · [**Read the Plugin SDK docs**](https://ovygram.github.io/ovygram-docs/)

## Plugin SDK

The SDK gives Python plugins access to Telegram events, messages, and chat history, along with APIs for native interfaces and plugin settings. Plugins can be distributed as a single `.ovyplugin` file or an `.ovyzip` package with multiple files.

The [Desktop SDK 6 documentation](https://ovygram.github.io/ovygram-docs/) covers the Python API, plugin lifecycle, settings, and packaging. Set `__desktop_sdk__` to the minimum version required by the APIs your plugin uses.

## Install a plugin

1. Download a Windows build from [Releases](https://github.com/Ovygram/Ovygram/releases). For Linux, see the [Linux build instructions below](#build-from-source).
2. Open **Settings → Plugins** in Ovygram, import the plugin file, and enable it.

Only enable plugins you trust. See the [installation and management guide](https://ovygram.github.io/ovygram-docs/getting-started/manage-plugins/) for verification, updates, and recovery.

## Build from source

Obtain your own Telegram `api_id` and `api_hash` by following [Telegram’s API credentials guide](https://core.telegram.org/api/obtaining_api_id). Replace the placeholders below locally. Do not commit your credentials.

<details>
<summary>Windows x64</summary>

#### 1. Prepare the x64 toolchain and checkout

Install Visual Studio 2026 with **Desktop development with C++**, MSVC **14.44**, and Windows SDK **10.0.26100.0**. Make Git, Python, CMake, and Ninja available on `PATH`. Run these commands in **Command Prompt**; adjust the Visual Studio path if you installed another edition or used a different location.

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=14.44
mkdir D:\TBuild
cd /d D:\TBuild
mkdir ThirdParty
mkdir Libraries
git clone --recursive https://github.com/Ovygram/Ovygram.git tdesktop
cd tdesktop
```

For an existing checkout, run `git submodule update --init --recursive` from the repository root instead of cloning again.

#### 2. Prepare Release dependencies and the Python bundle

Use the same x64 command prompt. The dependency recipe pins the required library revisions. Run the three groups in order.

```bat
cd Telegram
python ..\tools\ovygram\prepare_release_group.py foundation build\prepare\prepare.py
python ..\tools\ovygram\prepare_release_group.py qt build\prepare\prepare.py
python ..\tools\ovygram\prepare_release_group.py extras build\prepare\prepare.py
cd ..
python tools\ovygram\python_bundle.py --root D:/TBuild/plugin-python --downloads D:/TBuild/python-downloads --sdk Telegram/PluginSDK
```

If the dependency recipe staged Rust under `D:\TBuild\ThirdParty\rust`, select that toolchain in the same prompt before configuring:

```bat
set "RUSTUP_HOME=D:\TBuild\ThirdParty\rust\rustup"
set "CARGO_HOME=D:\TBuild\ThirdParty\rust\cargo"
set "PATH=%CARGO_HOME%\bin;%PATH%"
```

#### 3. Configure and compile

Run from the repository root:

```bat
python Telegram\configure.py -G "Ninja Multi-Config" ^
  -D CMAKE_CONFIGURATION_TYPES=Release ^
  -D OVYGRAM_PYTHON_ROOT=D:/TBuild/plugin-python ^
  -D DESKTOP_APP_DISABLE_AUTOUPDATE=ON ^
  -D DESKTOP_APP_DISABLE_CRASH_REPORTS=ON ^
  -D TDESKTOP_API_ID=YOUR_API_ID ^
  -D TDESKTOP_API_HASH=YOUR_API_HASH
cmake --build out --config Release --target Telegram --parallel 2
```

The CMake target is still named `Telegram`. The local build produces `out\Release\Ovygram.exe` with a `python` directory beside it. Adjust `--parallel` to fit your available memory.

</details>

<details>
<summary>Linux x64 (Arch Linux)</summary>

This build uses Arch system libraries and is intended for local use. Build in an environment compatible with your target systems if you plan to distribute the binary.

```sh
git clone --recursive https://github.com/Ovygram/Ovygram.git
cd Ovygram
```

For an existing checkout, update the pinned submodules with `git submodule update --init --recursive`.

#### Packages

The list comes from the Arch `telegram-desktop` package recipe, extended with
the libraries needed to build CPython:

```sh
sudo pacman -S --needed base-devel cmake ninja git python just gperf \
    boost libtg_owt range-v3 tl-expected microsoft-gsl \
    qt6-base qt6-declarative qt6-imageformats qt6-svg qt6-wayland qt6-shadertools \
    vulkan-headers glib2 glib2-devel gobject-introspection \
    abseil-cpp cairo ffmpeg fontconfig hunspell kcoreaddons libavif libfido2 \
    libheif libjpeg-turbo libjxl libpipewire libsrtp libvpx libxcomposite libxdamage \
    libxkbcommon libxrandr libxtst lz4 minizip openal openh264 opus pango pipewire \
    rnnoise tlottie xxhash \
    openssl libffi sqlite zlib bzip2 xz
```

Rust with `cargo` is also required: either the `rust` package or `rustup` with
an installed toolchain. `boost-libs` is not enough, because the headers and
`BoostConfig.cmake` are only in `boost`.

#### Libraries outside the repositories

`tde2e` and `wallet-engine` are not in the Arch repositories, so they are built
by hand from the revisions pinned in `Telegram/build/prepare/prepare.py`. The
working directory here is `../deps`, and the commands run from the source root:

```sh
mkdir -p ../deps
(
cd ../deps

git clone https://github.com/tdlib/td.git tde2e
cd tde2e && git checkout 51743df
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PWD/install" -DTD_E2E_ONLY=ON
cmake --build build && cmake --install build
cd ..

curl -fsSLO https://raw.githubusercontent.com/desktop-app/patches/8a28b8433af70771c3d101c776ad837a94bd47ec/wallet-engine.patch
git clone https://github.com/i582/wallet-engine.git
cd wallet-engine
git checkout e59e0d89d7ee90c388bf36e3334c5b276f396697
git apply ../wallet-engine.patch
just build && just bindings-cpp
install -Dm644 target/release/libwallet_engine.a -t install/lib/
install -Dm644 bindings/cpp-experimental/* -t install/include/wallet_engine/
)
```

#### Bundled Python

There are no official CPython binaries for Linux, so `python_bundle.py` builds
the pinned CPython 3.13.16 source archive. The system interpreter only runs the
script and does not end up in the client. A compiler, `make` and the development
packages of OpenSSL, libffi, SQLite, zlib, bzip2 and xz are required: if a module
depending on them fails to build, the script exits with an error.

```sh
python3 tools/ovygram/python_bundle.py --root ../plugin-python --downloads ../python-downloads --sdk Telegram/PluginSDK
```

#### Linux configuration and compilation

Paths must be absolute. `BUILD_EMBED_IGNORE=ON` is required for CMake 4.4 and
newer, otherwise the `cppgir` submodule stops generation with an
`install-absolute-destination` error.

```sh
python3 Telegram/configure.py \
    -D BUILD_EMBED_IGNORE=ON \
    -D OVYGRAM_PYTHON_ROOT=/abs/path/plugin-python \
    -D tde2e_DIR=/abs/path/deps/tde2e/install/lib/cmake/tde2e \
    -D CMAKE_PREFIX_PATH=/abs/path/deps/wallet-engine/install \
    -D TDESKTOP_API_ID=YOUR_API_ID \
    -D TDESKTOP_API_HASH=YOUR_API_HASH
cmake --build out --config Release --target Telegram --parallel 4
```

Build outside any Python virtual environment: `g-ir-scanner` runs through
`python3` from `PATH`, and without `setuptools` in the environment it fails with
`No module named 'distutils'`. Choose the number of parallel jobs by available
memory.

A `python` directory with `ovygram_host.so`, `libpython3.13.so.1.0`,
`python313.zip` and the extension modules appears next to the binary. To check
the host and the interpreter without building the whole client:

```sh
tools/ovygram/plugin_host_smoke.sh . ../plugin-python
```

#### System Python

Instead of building CPython, you can use a system Python 3.13 or newer. Prepare
the bundle with `--system-python` (it then contains only pybind11 and the SDK)
and add `-D OVYGRAM_SYSTEM_PYTHON=ON` to the configuration. The option is off by
default. Such a build is tied to the Python version of the system it was built
on, so it suits local use rather than distribution.

The build output is `out/Release/Ovygram`. Keep the `python/` directory next to it for plugin support.

</details>

<details>
<summary>Linux x64 (Docker build environment)</summary>

On the host, install Docker, Git, and [Poetry](https://python-poetry.org/). The repository’s preparation script builds the `tdesktop:centos_env` image. Run the following from a local checkout of Ovygram, with its submodules initialized:

```sh
git submodule update --init --recursive
./Telegram/build/prepare/linux.sh
docker run --rm -it \
  -u "$(id -u):$(id -g)" \
  -v "$PWD:/usr/src/tdesktop" \
  -w /usr/src/tdesktop \
  tdesktop:centos_env bash
```

Inside the container, build the Python bundle there too. This requires a compiler, `make`, and development headers for OpenSSL, libffi, SQLite, zlib, bzip2, and xz. The bundle is then built against the container’s libraries instead of the host’s.

```sh
python3 tools/ovygram/python_bundle.py \
  --root "$PWD/plugin-python" \
  --downloads "$PWD/python-downloads" \
  --sdk Telegram/PluginSDK

/usr/src/tdesktop/Telegram/build/docker/centos_env/build.sh \
  -D OVYGRAM_PYTHON_ROOT=/usr/src/tdesktop/plugin-python \
  -D TDESKTOP_API_ID=YOUR_API_ID \
  -D TDESKTOP_API_HASH=YOUR_API_HASH
```

The `out/` directory is written to your mounted checkout. Release is the default; pass `-e CONFIG=Debug` to `docker run` for a debug build.

</details>

## License

Ovygram is based on [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) and licensed under GPL-3.0-or-later with the upstream OpenSSL linking exception. Third-party components retain their own licenses. See [LICENSE](LICENSE), [LEGAL](LEGAL), and [NOTICE](NOTICE).
