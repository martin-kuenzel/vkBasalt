# vkBasalt
vkBasalt is a Vulkan post processing layer to enhance the visual graphics of games.

Currently, the build in effects are:
- Contrast Adaptive Sharpening
- Denoised Luma Sharpening
- Fast Approximate Anti-Aliasing
- Enhanced Subpixel Morphological Anti-Aliasing
- 3D color LookUp Table

It is also possible to use Reshade Fx shaders.

## Disclaimer
This is one of my first projects ever, so expect it to have bugs. Use it at your own risk.

## Building from Source

### Dependencies
Before building, you will need:
- GCC >= 9
- X11 and XCB development files
- glslang
- SPIR-V Headers
- Vulkan Headers

### Building

**These instructions use `--prefix=/usr`, which is generally not recommened since vkBasalt will be installed in directories that are meant for the package manager. The alternative is not setting the prefix, it will then be installed in `/usr/local`. But you need to make sure that `ld` finds the library since /usr/local is very likely not in the default path.** 

In general, prefer using distro provided packages.

```
git clone https://github.com/DadSchoorse/vkBasalt.git
cd vkBasalt
```

#### 64bit

```
meson setup --buildtype=release --prefix=/usr builddir
ninja -C builddir install
```
#### 32bit

Make sure that `PKG_CONFIG_PATH=/usr/lib32/pkgconfig` and `--libdir=lib32` are correct for your distro and change them if needed. On Debian based distros you need to replace `lib32` with `lib/i386-linux-gnu`, for example.
```
ASFLAGS=--32 CFLAGS=-m32 CXXFLAGS=-m32 PKG_CONFIG_PATH=/usr/lib32/pkgconfig meson setup --prefix=/usr --buildtype=release --libdir=lib32 -Dwith_json=false builddir.32
ninja -C builddir.32 install
```

## Packaging status

[Debian](https://tracker.debian.org/pkg/vkbasalt) `sudo apt install vkbasalt`

[Fedora](https://src.fedoraproject.org/rpms/vkBasalt) `sudo dnf install vkBasalt`

[Void Linux](https://github.com/void-linux/void-packages/blob/master/srcpkgs/vkBasalt/template) `sudo xbps-install vkBasalt`

## Usage
Enable the layer with the environment variable.

### Standard
When using the terminal or an application (.desktop) file, execute:
```ini
ENABLE_VKBASALT=1 yourgame
```

### Lutris
With Lutris, follow these steps below:
1. Right click on a game, and press `configure`.
2. Go to the `System options` tab and scroll down to `Environment variables`.
3. Press on `Add`, and add `ENABLE_VKBASALT` under `Key`, and add `1` under `Value`.

### Steam
With Steam, edit your launch options and add:
```ini
ENABLE_VKBASALT=1 %command% 
```

## Configure

Settings like the CAS sharpening strength can be changed in the config file.
The config file will be searched for in the following locations:
* a file set with the environment variable`VKBASALT_CONFIG_FILE=/path/to/vkBasalt.conf`
* `vkBasalt.conf` in the working directory of the game
* `$XDG_CONFIG_HOME/vkBasalt/vkBasalt.conf` or `~/.config/vkBasalt/vkBasalt.conf` if `XDG_CONFIG_HOME` is not set
* `$XDG_DATA_HOME/vkBasalt/vkBasalt.conf` or `~/.local/share/vkBasalt/vkBasalt.conf` if `XDG_DATA_HOME` is not set
* `/etc/vkBasalt.conf`
* `/etc/vkBasalt/vkBasalt.conf`
* `/usr/share/vkBasalt/vkBasalt.conf`

If you want to make changes for one game only, you can create a file named `vkBasalt.conf` in the working directory of the game and change the values there.

#### Reshade Fx shaders

To run reshade fx shaders e.g. shaders from the [reshade repo](https://github.com/crosire/reshade-shaders), you have to set `reshadeTexturePath` and `reshadeIncludePath` to the matching dirctories from the repo. To then use a specific shader you need to set a custom effect name to the shader path and then add that effect name to `effects` like every other effect.

```ini
effects = colorfulness:denoise

colorfulness = /home/user/reshade-shaders/Shaders/Colourfulness.fx
denoise = /home/user/reshade-shaders/Shaders/Denoise.fx
reshadeTexturePath = /home/user/reshade-shaders/Textures
reshadeIncludePath = /home/user/reshade-shaders/Shaders
```

#### Ingame Input

The [HOME key](https://en.wikipedia.org/wiki/Home_key) can be used to disable and re-enable the applied effects, the key can also be changed in the config file. This is based on X11 so it won't work on pure wayland. It **should** however at least not crash without X11.


#### Overlay

The [END key](https://en.wikipedia.org/wiki/End_key) opens and closes an overlay to control the effects while the game is running. The key can be changed with `overlayKey` in the config file.

- `Effects active` turns everything on or off, like the HOME key. The selection of the single effects is kept.
- Every effect has its own checkbox.
- `Settings` below an effect contains its options, like the sharpness of `cas`. Changes are applied immediately, or as soon as the slider stops if that takes too long. `Reset` goes back to the values of the config file.
- `Save` writes the changes to the config file, see [Saving](#saving). Without it they are lost when the game is closed.

The overlay can be used with the mouse, or with the arrow keys and space or enter if the game captures the mouse. To move a slider with the keyboard, press space or enter, change it with left and right and press space or enter again.

Only the effects listed in `effects` are available. To have more effects at hand without using them from the start, add them to `disabledEffects` as well:

```ini
effects = smaa:cas:lut
disabledEffects = smaa:lut
```

Good to know:
- Effects with the same option share its value, e.g. both effects of `effects = cas:cas`.
- An effect that is turned off is replaced by a copy of the image, which is cheap but not entirely free. If all effects are off, only a single copy is left.
- The mouse and the keyboard are blocked for the game while the overlay is open, see below.
- Like the HOME key, this needs X11 or XWayland.

While the overlay is open and the game has the focus, mouse and keyboard events are kept away from the game. The mouse is only blocked while it is over the window of the game. This can be turned off with `overlayBlockInput = False`. It has some limits:
- Raw input (XInput 2.1 or newer) can't be blocked. Games that use it for the mouse still turn the camera, and raw buttons and keys get through as well.
- Gamepads are not blocked, and neither are games that read `/dev/input` directly or run on native Wayland.
- If the game has grabbed the mouse or the keyboard for itself, which is common while it captures the mouse, that device can't be blocked. The overlay shows a hint then. It often helps to open the menu of the game first.
- Keys and buttons that are already held stay with the game until they are released. The game also sees the key press that opens the overlay, but not the one that closes it, unless the key is held for longer than a second.
- Shortcuts of the desktop with Alt or Super, e.g. Alt+Tab, still work, because nothing is blocked while one of these keys is held. Other global shortcuts, e.g. the volume keys or Super on its own, don't work until the overlay is closed.
- If the game stops drawing, it gets the input back after about a second. This doesn't work if the whole process is stopped, e.g. by a debugger.

#### Saving

`Save` in the overlay changes the options of the effects, `disabledEffects` and `enableOnLaunch` (the state of `Effects active`, also if it was changed with the HOME key). Only the options that were changed are written, everything else in the file, like comments, stays as it is.

The changes are written to the config file that was loaded. System-wide files, like the ones in `/etc`, are never changed. If one of them was loaded, or there is no config file at all, `$XDG_CONFIG_HOME/vkBasalt/vkBasalt.conf` or `~/.config/vkBasalt/vkBasalt.conf` is created as a changed copy and used from then on. The same happens if the file in `XDG_DATA_HOME` is read-only. The other files have precedence over that copy, so the overlay shows an error if they are read-only.

An effect that is used more than once, e.g. `effects = cas:cas`, can only be saved as turned off if all of its uses are off, since `disabledEffects` contains names.

#### Debug Output

The amount of debug output can be set with the `VKBASALT_LOG_LEVEL` env var, e.g. `VKBASALT_LOG_LEVEL=debug`. Possible values are: `trace, debug, info, warn, error, none`.

By default the logger outputs to stderr, a file as output location can be set with the `VKBASALT_LOG_FILE` env var, e.g. `VKBASALT_LOG_FILE="vkBasalt.log"`.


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
No. Shaders that need multiple techniques do not work, there might still be problems with stencil and blending and depth buffer access isn't ready yet.
#### You said that "depth buffer access isn't ready yet", what does this mean?
There is a wip version that you can enable with `depthCapture = on`. It will lead to many problems especially on non nvidia hardware. Also the selected depth buffer isn't always the one you would want.
#### Is there a way to change settings for reshade shaders?
Yes, in the [Overlay](#overlay) or by adding the name of the variable to the config file, e.g. `Strength = 0.5` for `uniform float Strength`. Vectors like colors are not available in the overlay, since all of their components would get the same value. The same goes for variables that have the name of an effect in `effects`. For everything else you can edit the shader file.
