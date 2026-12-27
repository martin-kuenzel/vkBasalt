# Building and installing

Without building: the [releases](https://github.com/martin-kuenzel/vkBasalt/releases) of this fork contain a prebuilt tarball, see the [README](../README.md#installation).

The packages of the distros, like `vkbasalt` of Debian, Ubuntu and the AUR, are built from the [original project](https://github.com/DadSchoorse/vkBasalt). They don't contain the overlay and the other changes of this fork. Remove them before you install this version. Both use the same layer name, so only one of them is used, and with `--prefix=/usr` files of the package might be overwritten.

- [Requirements](#requirements)
- [Dependencies](#dependencies)
- [Getting the source](#getting-the-source)
- [Building](#building): [for one user](#for-one-user), [for the whole system](#for-the-whole-system), [32 bit](#32-bit)
- [Checking the installation](#checking-the-installation)
- [Meson options](#meson-options)
- [Unit tests](#unit-tests) and [integration tests](#integration-tests)
- [Updating](#updating) and [uninstalling](#uninstalling)
- [Common errors](#common-errors)

## Requirements

| | Needed |
| --- | --- |
| Compiler | GCC 9 or newer, for C++20 (`-std=c++2a`) |
| Build tools | Meson and Ninja, `pkg-config`, `glslangValidator` |
| Headers | Vulkan, SPIR-V, X11 and XCB |
| At runtime | `libX11`, `libxcb`, `libstdc++`, a Vulkan loader and driver |

Oldest releases that should work:

| Distro | GCC | State |
| --- | --- | --- |
| Ubuntu 24.04 | 13 | tested |
| Ubuntu 22.04 | 11 | the versions of GCC, Meson and the Vulkan headers were tested on 24.04 |
| Ubuntu 20.04 | 9 | the versions of GCC, Meson and the Vulkan headers were tested on 24.04 |
| Debian 11 | 10 | the versions of GCC, Meson and the Vulkan headers were tested on 24.04 |
| Arch Linux | current | not tested, the package names are the ones of the AUR package |

## Dependencies

### Ubuntu and Debian

```
sudo apt install build-essential git meson ninja-build pkg-config glslang-tools spirv-headers libvulkan-dev libx11-dev libxcb1-dev
```

Don't replace `build-essential` with only `g++`. Without its `dpkg-dev` package, Meson installs the library to `lib64`, where it isn't found.

For the [32 bit library](#32-bit) as well:

```
sudo dpkg --add-architecture i386
sudo apt update
sudo apt install g++-multilib libx11-dev:i386 libxcb1-dev:i386
```

`vkcube` and `vulkaninfo`, which are used for testing, are in `vulkan-tools`.

### Arch Linux

```
sudo pacman -S --needed base-devel git meson ninja glslang spirv-headers vulkan-headers libx11 libxcb
```

For the [32 bit library](#32-bit), enable the `[multilib]` repository in `/etc/pacman.conf`, and then:

```
sudo pacman -Syu --needed lib32-gcc-libs lib32-libx11 lib32-libxcb
```

`vkcube` and `vulkaninfo`, which are used for testing, are in `vulkan-tools`.

### What they are for

| Dependency | Ubuntu, Debian | Arch |
| --- | --- | --- |
| C and C++ compiler | `build-essential` | `base-devel` |
| Meson, Ninja | `meson`, `ninja-build` | `meson`, `ninja` |
| finds X11 and XCB | `pkg-config` | `pkgconf` in `base-devel` |
| compiles the built-in shaders | `glslang-tools` | `glslang` |
| used by the ReShade compiler | `spirv-headers` | `spirv-headers` |
| Vulkan headers | `libvulkan-dev` | `vulkan-headers` |
| keyboard and mouse input | `libx11-dev`, `libxcb1-dev` | `libx11`, `libxcb` |

Dear ImGui, the ReShade compiler and stb are part of the source.

## Getting the source

```
git clone -b main https://github.com/martin-kuenzel/vkBasalt.git
cd vkBasalt
```

`main` is the released version, `dev` contains the changes for the next one. To build a certain release, use `git checkout vX.Y.Z`.

## Building

vkBasalt consists of a library, `libvkbasalt.so`, and a JSON file that tells the Vulkan loader about it. The loader looks for the JSON file in `share/vulkan/implicit_layer.d` in these places:

- `$XDG_DATA_HOME`, or `~/.local/share` if it isn't set
- `$XDG_DATA_DIRS`, or `/usr/local/share` and `/usr/share` if it isn't set

By default the JSON file only contains the name of the library, which then has to be in the search path of the dynamic linker (`ld.so`). With `-Dappend_libdir_vkbasalt=true` it contains the full path instead, so this always works with the prefixes below.

### For one user

This needs no root permissions and doesn't touch the files of the package manager.

```
meson setup --buildtype=release --prefix="$HOME/.local" -Dappend_libdir_vkbasalt=true builddir
ninja -C builddir
ninja -C builddir install
```

`-Dappend_libdir_vkbasalt=true` is needed here. `~/.local/lib` isn't in the search path of the linker, so vkBasalt would just not be loaded, without a message. The alternative is to start every game with `LD_LIBRARY_PATH` set to the directory of the library.

### For the whole system

In `/usr/local`, which is not managed by the package manager:

```
meson setup --buildtype=release -Dappend_libdir_vkbasalt=true builddir
ninja -C builddir
sudo ninja -C builddir install
```

Without `-Dappend_libdir_vkbasalt=true` you have to run `sudo ldconfig` afterwards. That is enough on Ubuntu and Debian. On Arch `/usr/local/lib` isn't in the search path, so it also has to be added to a file in `/etc/ld.so.conf.d`.

In `/usr`:

```
meson setup --buildtype=release --prefix=/usr builddir
ninja -C builddir
sudo ninja -C builddir install
```

This needs no additional option, but puts files where only the package manager should do it. It makes sense if you build a package. To collect the files in another directory, install with `DESTDIR=/path/to/package ninja -C builddir install`.

The prefix also decides where vkBasalt looks for the system-wide [config file](configuration.md#config-file): `/etc` with `--prefix=/usr`, otherwise `PREFIX/etc`, e.g. `/usr/local/etc`. The config of the user in `~/.config` works with every prefix.

### 32 bit

Games that are 32 bit programs need a 32 bit library, no matter if they run natively, or with Wine or Proton. It is installed in addition to the 64 bit one, with the same prefix and the same `append_libdir_vkbasalt`. They share one JSON file, so `-Dwith_json=false` avoids to install it twice. `-Dwith_tools=false` keeps the 64 bit version of [vkbasalt-shader-check](shader-check.md), otherwise it would be replaced by the 32 bit one.

`--libdir` and `PKG_CONFIG_PATH` depend on the distro:

| | `--libdir` | `PKG_CONFIG_PATH` |
| --- | --- | --- |
| Ubuntu, Debian | `lib/i386-linux-gnu` | `/usr/lib/i386-linux-gnu/pkgconfig` |
| Arch | `lib32` | `/usr/lib32/pkgconfig` |

For one user on Ubuntu or Debian:

```
CFLAGS="-m32 -msse2 -mfpmath=sse" CXXFLAGS="-m32 -msse2 -mfpmath=sse" \
PKG_CONFIG_PATH=/usr/lib/i386-linux-gnu/pkgconfig \
meson setup --buildtype=release --prefix="$HOME/.local" --libdir=lib/i386-linux-gnu \
    -Dappend_libdir_vkbasalt=true -Dwith_json=false -Dwith_tools=false builddir.32
ninja -C builddir.32
ninja -C builddir.32 install
```

For one user on Arch:

```
CFLAGS="-m32 -msse2 -mfpmath=sse" CXXFLAGS="-m32 -msse2 -mfpmath=sse" \
PKG_CONFIG_PATH=/usr/lib32/pkgconfig \
meson setup --buildtype=release --prefix="$HOME/.local" --libdir=lib32 \
    -Dappend_libdir_vkbasalt=true -Dwith_json=false -Dwith_tools=false builddir.32
ninja -C builddir.32
ninja -C builddir.32 install
```

For the whole system, change `--prefix` and install with `sudo` like above.

Meson still reports `x86_64` as the host machine, that is fine. `-msse2 -mfpmath=sse` calculates like the 64 bit version. Without it the library works, but some of the unit tests can fail because of rounding.

## Checking the installation

```
VKBASALT_LOG_LEVEL=info vkcube
```

vkBasalt is active in every Vulkan program, but without `VKBASALT_LOG_LEVEL=info` it only logs problems. The terminal has to show messages that start with `vkBasalt`, at least one of these:

```
vkBasalt info:  config file: /home/user/.config/vkBasalt/vkBasalt.conf
vkBasalt info:  no config file found, using the defaults
```

The second one only means that there is no config file yet, there are no effects then until you turn them on in the overlay. For a first config, copy the example:

```
mkdir -p ~/.config/vkBasalt
cp config/vkBasalt.conf ~/.config/vkBasalt/
```

If there is no message, ask the loader for the reason:

```
VK_LOADER_DEBUG=error,layer vkcube 2>&1 | grep -i basalt
```

`vulkaninfo --summary` lists `VK_LAYER_VKBASALT_post_processing` if the loader has found the JSON file. It does so even if vkBasalt is turned off with `DISABLE_VKBASALT` or the library is missing, so that alone doesn't prove that it works.

The architecture of a library is shown by `file`, e.g. `file ~/.local/lib/*/vkbasalt/libvkbasalt.so`.

## Meson options

`meson configure builddir` lists all of them with their current values. `meson configure builddir -Doption=value` changes one.

| Option | Default | |
| --- | --- | --- |
| `-Dwith_so` | `true` | build and install the library, also builds the tests |
| `-Dwith_json` | `true` | install the JSON file |
| `-Dwith_tools` | `true` | build and install [vkbasalt-shader-check](shader-check.md) to `PREFIX/bin`, only if `with_so` is on as well |
| `-Dwith_integration_tests` | `false` | also build the [integration tests](#integration-tests), needs `with_so` and `with_json` |
| `-Dappend_libdir_vkbasalt` | `false` | install the library to `LIBDIR/vkbasalt` and write its full path to the JSON file. The path is `PREFIX/$LIB/vkbasalt`, the linker replaces `$LIB` with the directory of the architecture. So `--libdir` has to be that directory: `lib/x86_64-linux-gnu` and `lib/i386-linux-gnu` on Ubuntu and Debian, `lib` and `lib32` on Arch. |
| `--buildtype` | `debug` | use `release`, the default is slower |
| `--prefix` | `/usr/local` | |
| `--libdir` | depends on the distro | relative to the prefix |
| `--datadir` | `share` | the JSON file is installed to `DATADIR/vulkan/implicit_layer.d` |
| `--sysconfdir` | `etc`, `/etc` with `--prefix=/usr` | directory of the system-wide config file |

`-Db_lto=true`, `--unity=on` and other options of Meson itself are described in its [documentation](https://mesonbuild.com/Builtin-options.html).

## Unit tests

```
meson test -C builddir --print-errorlogs
```

They need neither a GPU nor X11. The one of `vkbasalt-shader-check` uses Python, which is there because Meson needs it too.

### Integration tests

They run a small Vulkan program with vkBasalt, compare the presented images and let Vulkan calls fail. A problem with vkBasalt must never affect the program, and has to be shown to the user.

```
meson configure builddir -Dwith_integration_tests=true
meson test -C builddir --print-errorlogs --suite integration
```

They only use lavapipe, the software driver of Mesa, and neither your config files nor your desktop. Tests are skipped if something they need is missing. On Ubuntu and Debian:

```
sudo apt install mesa-vulkan-drivers vulkan-validationlayers xvfb libxtst6
```

`python3 tests/run.py --list` shows all of them. The descriptions of the cases are in the same file.

## Updating

```
git pull
ninja -C builddir
ninja -C builddir install
```

Use `sudo` for the last command if you did so before. The 32 bit library in `builddir.32` has to be updated as well. If the build fails after an update of the distro, delete the build directories and start again with `meson setup`.

Games that are already running keep using the old version. The changes are listed in the [changelog](../CHANGELOG.md).

## Uninstalling

```
ninja -C builddir uninstall
ninja -C builddir.32 uninstall
```

Use `sudo` if you installed with it. This needs the build directory that was used for the installation. Otherwise delete `libvkbasalt.so`, `bin/vkbasalt-shader-check` and `share/vulkan/implicit_layer.d/vkBasalt.json` in the prefix. The config file is kept.

To only turn vkBasalt off, set `DISABLE_VKBASALT=1` for a program, or use the option `autoActivate = False` for all of them. See [Usage](../README.md#usage).

## Common errors

| Message or problem | Solution |
| --- | --- |
| `Program 'glslangValidator' not found` | install `glslang-tools` (Ubuntu, Debian) or `glslang` (Arch) |
| `Dependency "x11" not found` | install `libx11-dev` or `libx11`. For 32 bit install `libx11-dev:i386` or `lib32-libx11` and check `PKG_CONFIG_PATH`. |
| `spirv/unified1/spirv.hpp: No such file or directory` | install `spirv-headers` |
| `vulkan/vulkan.h: No such file or directory` | install `libvulkan-dev` or `vulkan-headers` |
| `unrecognized command line option '-std=c++2a'`, or errors about `ends_with` | GCC is too old |
| `Compiler c++ cannot compile programs` with `-m32`, or `bits/c++config.h` is missing | install `g++-multilib` or `lib32-gcc-libs` |
| linking the 32 bit library fails with `skipping incompatible` | the 64 bit libraries were found, check `PKG_CONFIG_PATH` and use a new build directory |
| `libvkbasalt.so: cannot open shared object file` with `VK_LOADER_DEBUG=error` | the linker doesn't find the library. Use `-Dappend_libdir_vkbasalt=true`, or run `sudo ldconfig` after installing to `/usr/local`. |
| `libvkbasalt.so: wrong ELF class` | harmless if the library for the game's architecture is found as well, otherwise it is missing or `--libdir` is wrong |
| nothing happens in a certain game | It is probably a 32 bit game and the [32 bit library](#32-bit) is missing. |
| nothing happens in any game | `DISABLE_VKBASALT` must not be set, not even to `0`. With `autoActivate = False` in the config file, `ENABLE_VKBASALT` has to be exactly `1`. |
| the overlay doesn't open | The package of the distro is still installed, or there is no X11 or XWayland. |
