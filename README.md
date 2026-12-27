# vkBasalt
vkBasalt is a Vulkan post processing layer to enhance the visual graphics of games.

The built-in effects are:
- Contrast Adaptive Sharpening
- Denoised Luma Sharpening
- Fast Approximate Anti-Aliasing
- Enhanced Subpixel Morphological Anti-Aliasing
- Debanding
- 3D color LookUp Table

It is also possible to use Reshade Fx shaders.

## About this fork

This is a fork of [DadSchoorse/vkBasalt](https://github.com/DadSchoorse/vkBasalt) by Georg Lehmann, who wrote vkBasalt. The original project is not responsible for the changes here, so please report problems with this version [here](https://github.com/martin-kuenzel/vkBasalt/issues).

What is different:
- an [overlay](#overlay) to turn effects on and off and to change their settings while the game is running, and to save them
- all effects that exist can be used in the overlay, without adding them to the config first
- `.fx` files in `reshadeIncludePath` are found automatically
- shaders that don't work are skipped instead of crashing the game
- it is [active in every Vulkan program](#usage) without setting an environment variable, which can be turned off
- problems don't affect the game and are shown as a [desktop notification](#problem-notifications)
- no effects until you choose some, and [every game gets its own profile](#overlay) when you save in the overlay
- new options: `autoActivate`, `overlayKey`, `overlayBlockInput` and `disabledEffects`

Existing config files keep working, but without the `effects` option there are no effects instead of `cas`. The [changelog](CHANGELOG.md) contains all changes.

## Documentation

- [Configuration](docs/configuration.md): all options, effects and environment variables
- [Checking shaders](docs/shader-check.md): find out which ReShade shaders work
- [Building](docs/building.md): detailed instructions for Ubuntu, Debian and Arch Linux
- [Releasing](docs/releasing.md) and [design of the overlay](docs/overlay-tasks.md), for developers

## Disclaimer
Expect it to have bugs. Use it at your own risk.

## Installation

The [releases](https://github.com/martin-kuenzel/vkBasalt/releases) contain a prebuilt tarball for 64 bit systems. It needs glibc 2.34 and the libstdc++ of GCC 11 or newer, e.g. Ubuntu 22.04, Debian 12 or Arch Linux. To install it for one user:

```
mkdir -p ~/.local
tar -xzf vkBasalt-X.Y.Z-x86_64.tar.gz -C ~/.local
```

The packages of the distros ([Debian](https://tracker.debian.org/pkg/vkbasalt) and Ubuntu, [Fedora](https://src.fedoraproject.org/rpms/vkBasalt), [Void Linux](https://github.com/void-linux/void-packages/blob/master/srcpkgs/vkBasalt/template), AUR) contain the original vkBasalt without the changes of this fork. Remove them before you install this version.

### Building from Source

You need GCC >= 9, Meson, Ninja, pkg-config, glslang, and the development files of X11, XCB, Vulkan and SPIR-V. This installs the 64 bit version for one user:

```
git clone -b main https://github.com/martin-kuenzel/vkBasalt.git
cd vkBasalt
meson setup --buildtype=release --prefix="$HOME/.local" -Dappend_libdir_vkbasalt=true builddir
ninja -C builddir install
```

32 bit games need the 32 bit version as well. That, the names of the packages, the installation for the whole system and solutions for common errors are described in [docs/building.md](docs/building.md).

## Usage
Once installed, vkBasalt is active in every program that uses Vulkan, no environment variable is needed. No effects are applied until you turn them on in the [overlay](#overlay) or in the [config file](#configure), so other programs like browsers look the same as before.

### Turning vkBasalt off
Set the environment variable `DISABLE_VKBASALT` for programs that should run without vkBasalt. Only its presence matters, so `DISABLE_VKBASALT=0` turns vkBasalt off as well. It takes precedence over everything else.

#### Standard
When using the terminal or an application (.desktop) file, execute:
```ini
DISABLE_VKBASALT=1 yourgame
```

#### Lutris
With Lutris, follow these steps below:
1. Right click on a game, and press `configure`.
2. Go to the `System options` tab and scroll down to `Environment variables`.
3. Press on `Add`, and add `DISABLE_VKBASALT` under `Key`, and add `1` under `Value`.

#### Steam
With Steam, edit your launch options and add:
```ini
DISABLE_VKBASALT=1 %command%
```

### Only in chosen programs
To turn the automatic activation off, set this option in the [config file](#configure):
```ini
autoActivate = False
```
vkBasalt then does nothing, except in programs that are started with `ENABLE_VKBASALT=1`, which can be set in the same places as above:
```ini
ENABLE_VKBASALT=1 yourgame
```
The value has to be exactly `1`. Without `autoActivate = False` the variable has no effect, in particular `ENABLE_VKBASALT=0` doesn't turn vkBasalt off.

Only the first config file that is found counts. If a game has its own profile or `vkBasalt.conf` without `autoActivate`, vkBasalt is active there, even if the option is `False` in the global file.

## Configure

Without a config file there are no effects. The easiest way is to choose them in the [overlay](#overlay) and to save them there, which creates a profile for that game: `~/.config/vkBasalt/profiles/<executable>.conf`, e.g. `vkcube.conf` or `Game.exe.conf`.

For settings that all programs without a profile use, copy the [example](config/vkBasalt.conf) to `~/.config/vkBasalt/vkBasalt.conf`. Instead of a profile, a game can also have a file named `vkBasalt.conf` in its working directory, or you set `VKBASALT_CONFIG_FILE=/path/to/vkBasalt.conf`.

```ini
effects = smaa:cas
casSharpness = 0.6
```

All options, the other locations of the file and its exact syntax are described in [docs/configuration.md](docs/configuration.md).

#### Reshade Fx shaders

To run reshade fx shaders e.g. shaders from the [reshade repo](https://github.com/crosire/reshade-shaders), you have to set `reshadeTexturePath` and `reshadeIncludePath` to the matching directories from the repo. All `.fx` files in `reshadeIncludePath` are then available in the overlay, and in `effects` with their file name:

```ini
effects = Colourfulness:Denoise

reshadeTexturePath = /home/user/reshade-shaders/Textures
reshadeIncludePath = /home/user/reshade-shaders/Shaders
```

[vkBasalt_reshade](https://github.com/martin-kuenzel/vkBasalt_reshade) downloads collections of shaders and generates a matching config.

To use a shader from another place or with another name, set the name to its path:

```ini
effects = colorfulness

colorfulness = /home/user/my-shaders/Colourfulness.fx
```

#### Ingame Input

The [HOME key](https://en.wikipedia.org/wiki/Home_key) can be used to disable and re-enable the applied effects, the key can also be changed with `toggleKey` in the config file. This is based on X11 so it won't work on pure wayland. It **should** however at least not crash without X11.

#### Overlay

The [END key](https://en.wikipedia.org/wiki/End_key) opens and closes an overlay to control the effects while the game is running. The key can be changed with `overlayKey` in the config file.

- `Effects active` turns everything on or off, like the HOME key. The selection of the single effects is kept.
- Every effect has its own checkbox. At first there are the effects from `effects`, and `More effects` below contains all others that exist: the built-in ones, the shaders with a path in the config, and all shaders in `reshadeIncludePath`.
- `Settings` below an effect contains its options, like the sharpness of `cas`. Changes are applied immediately, or as soon as the slider stops if that takes too long. `Reset` goes back to the values of the config file.
- `Save` writes the changes to the profile of the game, so other programs are not affected. Without it they are lost when the game is closed. Effects from `More effects` that are turned on are added to `effects`, so they are active at the next start. If there is no profile yet, it is created as a copy of the global config file, which stays as it is. See [Saving](docs/configuration.md#saving) for the details.

The overlay can be used with the mouse, or with the arrow keys and space or enter if the game captures the mouse. Long lists scroll with the mouse wheel, unless `overlayBlockInput` is turned off, or with the scrollbar. In `More effects`, the letters lead to the first shader that starts with them. To move a slider with the keyboard, press space or enter, change it with left and right and press space or enter again.

Good to know:
- `More effects` are loaded when they are turned on, which causes a short stutter. They run after the effects from `effects`. As long as they are off, they don't cost anything, except for some memory: those that were turned off stay loaded until another one is loaded, so that you can compare the image quickly.
- If you want to turn an effect on without a stutter or at a certain position in the order, add it to `effects` and `disabledEffects`:

  ```ini
  effects = smaa:cas:lut
  disabledEffects = smaa:lut
  ```

- An effect from `effects` that is turned off is replaced by a copy of the image, which is cheap but not entirely free. If all effects are off, only a single copy is left.
- If a shader doesn't work, e.g. because it can't be compiled or a texture is missing, the reason is shown in the overlay, in a [notification](#problem-notifications) and in the log.
- Effects with the same option share its value, e.g. both effects of `effects = cas:cas`, or two shaders with a variable of the same name.
- Like the HOME key, this needs X11 or XWayland.

##### Input while the overlay is open

While the overlay is open and the game has the focus, mouse and keyboard events are kept away from the game. The mouse is only blocked while it is over the window of the game. This can be turned off with `overlayBlockInput = False`. It has some limits:
- Raw input (XInput 2.1 or newer) can't be blocked. Games that use it for the mouse still turn the camera, and raw buttons and keys get through as well.
- Gamepads are not blocked, and neither are games that read `/dev/input` directly or run on native Wayland.
- If the game has grabbed the mouse or the keyboard for itself, which is common while it captures the mouse, that device can't be blocked. The overlay shows a hint then. It often helps to open the menu of the game first.
- Keys and buttons that are already held stay with the game until they are released. The game also sees the key press that opens the overlay, but not the one that closes it, unless the key is held for longer than a second.
- Shortcuts of the desktop with Alt or Super, e.g. Alt+Tab, still work, because nothing is blocked while one of these keys is held. Other global shortcuts, e.g. the volume keys or Super on its own, don't work until the overlay is closed.
- If the game stops drawing, it gets the input back after about a second. This doesn't work if the whole process is stopped, e.g. by a debugger.

#### Debug Output

The amount of debug output can be set with the `VKBASALT_LOG_LEVEL` env var, e.g. `VKBASALT_LOG_LEVEL=debug`. Possible values are: `trace, debug, info, warn, error, none`. The default is `warn`, use `info` to see which config file and options are used.

By default the logger outputs to stderr, a file as output location can be set with the `VKBASALT_LOG_FILE` env var, e.g. `VKBASALT_LOG_FILE="vkBasalt.log"`. The file is only created if there is something to log.

#### Problem Notifications

If vkBasalt has a problem, the game is not affected. Effects that don't work are skipped, and if nothing else is possible the original image is shown. The problem is logged and shown as a desktop notification with the name of the program. `VKBASALT_NOTIFY=0` turns the notifications off. What they need and when they are shown is described in [docs/configuration.md](docs/configuration.md#notifications).

## FAQ

#### Why is it called vkBasalt?
It's a joke: vulkan post processing &#8594; after vulcan &#8594; basalt
#### Does vkBasalt work with dxvk and vkd3d?
Yes.
#### Will vkBasalt get me banned?
Maybe. To my knowledge this hasn't happened yet but don't blame me if your frog dies.
#### Will there be a openGl version?
No. I don't know anything about openGl and I don't want to either. Also openGl has no layer system like vulkan.
#### Is there a GUI?
Yes, see [Overlay](#overlay).
#### So is vkBasalt just a reshade port for linux?
Not really, most of the code was written from scratch. vkBasalt directly uses reshade source code for the shader compiler (thanks [@crosire](https://github.com/crosire)), but that's about it.
#### Does every reshade shader work?
No. Only the first technique of a shader is used, so shaders that need multiple techniques do not work. Compute shaders are not supported, there might still be problems with stencil and blending and depth buffer access isn't ready yet. Shaders that don't work are skipped, the overlay, a notification and the log contain the reason. [`vkbasalt-shader-check`](docs/shader-check.md) tells you beforehand which ones work.
#### You said that "depth buffer access isn't ready yet", what does this mean?
There is a wip version that you can enable with `depthCapture = on`. It will lead to many problems especially on non nvidia hardware. Also the selected depth buffer isn't always the one you would want.
#### Is there a way to change settings for reshade shaders?
Yes, in the [Overlay](#overlay) or by adding the name of the variable to the config file, e.g. `Strength = 0.5` for `uniform float Strength`. Vectors like colors are not available in the overlay, since all of their components would get the same value. The details are described in [docs/configuration.md](docs/configuration.md#options-of-shaders). For everything else you can edit the shader file.

## License

vkBasalt is licensed under the [zlib license](LICENSE), Copyright (c) 2019 - 2022 Georg Lehmann. The source also contains parts of other projects with their own licenses: [ReShade](src/reshade/LICENSE.md), [Dear ImGui](src/imgui/LICENSE.txt), and AMD, NVIDIA, SMAA, Niklas Haas and stb, see the headers of the files in `src`.
