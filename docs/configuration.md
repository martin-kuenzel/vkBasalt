# Configuration

Everything that vkBasalt understands: the config file, all of its options and the environment variables.
[`config/vkBasalt.conf`](../config/vkBasalt.conf) is an example that can be used as a starting point.

- [Quick start](#quick-start)
- [Config file](#config-file): [locations](#locations), [syntax](#syntax), [values](#values), [saving](#saving)
- [General options](#general-options)
- [Available effects](#available-effects)
- [Built-in effects](#built-in-effects): [cas](#cas), [dls](#dls), [fxaa](#fxaa), [smaa](#smaa), [deband](#deband), [lut](#lut)
- [ReShade shaders](#reshade-shaders)
- [Environment variables](#environment-variables)
- [Notifications](#notifications)

## Quick start

Sharpening with a fixed strength:

```ini
effects = cas
casSharpness = 0.6
```

Anti-aliasing and sharpening, with the color correction only one click away:

```ini
effects = smaa:cas:lut
disabledEffects = lut
lutFile = "/home/user/luts/warm.png"
```

ReShade shaders. One is used from the start, all others can be turned on in the overlay:

```ini
effects = cas:Vibrance
Vibrance = 0.3
reshadeTexturePath = /home/user/reshade-shaders/Textures
reshadeIncludePath = /home/user/reshade-shaders/Shaders
```

No effects at the start, everything is chosen in the overlay. This is also the default without a config file:

```ini
effects =
```

vkBasalt only in programs that are started with `ENABLE_VKBASALT=1`:

```ini
autoActivate = False
```

## Config file

### Locations

The first file that can be read is used, the others are ignored. They are not merged.

1. the file in the environment variable `VKBASALT_CONFIG_FILE`
2. `vkBasalt.conf` in the working directory of the game
3. the [profile](#profiles) of the program, `$XDG_CONFIG_HOME/vkBasalt/profiles/<executable>.conf`, or in `~/.config/vkBasalt/profiles` if `XDG_CONFIG_HOME` is not set
4. `$XDG_CONFIG_HOME/vkBasalt/vkBasalt.conf`, or `~/.config/vkBasalt/vkBasalt.conf` if `XDG_CONFIG_HOME` is not set
5. `$XDG_DATA_HOME/vkBasalt/vkBasalt.conf`, or `~/.local/share/vkBasalt/vkBasalt.conf` if `XDG_DATA_HOME` is not set
6. `/etc/vkBasalt.conf`
7. `/etc/vkBasalt/vkBasalt.conf`
8. `/usr/share/vkBasalt/vkBasalt.conf`

The last three depend on the prefix that vkBasalt was built with, see [building.md](building.md#for-the-whole-system).
With the default prefix they are in `/usr/local/etc` and `/usr/local/share`.

The name of the used file is in the [log](#environment-variables) with `VKBASALT_LOG_LEVEL=info`. Without any file, the defaults are used, so there are no effects.
If a file exists but can't be read, or the one in `VKBASALT_CONFIG_FILE` doesn't exist, that is [shown](#notifications) and the search continues.

The file is read once when the game starts. Later changes with an editor need a restart of the game, changes in the overlay don't.

### Profiles

A profile is a config file for one program. The overlay creates it when you [save](#saving), but you can also write it yourself.
Its name is the file name of the program with `.conf` at the end, upper and lower case matter:

| Program | Profile |
| --- | --- |
| `/usr/bin/vkcube` | `vkcube.conf` |
| `C:\Games\My Game\Game.exe` with Wine or Proton | `Game.exe.conf` |

- Programs with the same file name share a profile, no matter in which directory they are. That includes games that run in an interpreter like `java` or `python3.12`.
  For these, use a `vkBasalt.conf` in the working directory or `VKBASALT_CONFIG_FILE` instead. Both have precedence over the profile.
- To go back to the global file, delete the profile.

A profile has to contain all options that you need, since the global file isn't read then. The same is true for a `vkBasalt.conf` in the working directory and the file in `VKBASALT_CONFIG_FILE`.
That includes [`autoActivate`](#autoactivate). Without it vkBasalt is active in that game, even if it is `False` in the global file.
So later changes in the global file, e.g. of `reshadeIncludePath`, don't affect programs that already have a profile.

### Syntax

One option per line:

```ini
#a comment
name = value #another comment
path = "/home/user/my shaders" #quotes are needed because of the space
```

- Names and values are case-sensitive.
- `#` starts a comment, also behind a value.
- Spaces and tabs are removed everywhere, also inside of a name or value. `/my shaders/a.fx` becomes `/myshaders/a.fx`.
- Between double quotes, spaces, tabs, `#` and `=` are kept. Values with one of them need quotes. Names can be quoted as well.
- There is no way to write a double quote as part of a value, `\` has no special meaning. Single quotes are normal characters.
- A missing second quote is not an error, the rest of the line belongs to the value then.
- If an option is set more than once, the last value wins.
- Options without a value are ignored, as if they were not there. So `overlayKey =` means the default `End`, not "no key".
- Lines without `=` are ignored, and so are options that don't exist. There is no warning for misspelled names.
- There are no sections. A line like `[cas]` is ignored.
- Windows line endings are fine. The file has to be UTF-8 without a byte order mark, otherwise the first line isn't recognized.
- `~` and variables like `$HOME` are not replaced. Relative paths start at the working directory of the game, so better use absolute ones.

### Values

| Type | Accepted | Good to know |
| --- | --- | --- |
| bool | `True`, `true`, `1`, `False`, `false`, `0` | others like `on`, `yes` or `TRUE` are invalid |
| int | whole numbers, e.g. `16` or `-1` | everything after the number is ignored, `3.7` is read as `3` |
| float | `0.5`, `.5`, `1`, `-0.25`, `1e-2`, `0.5f` | always with a point, `0,5` is invalid |
| string | any text | |
| list | texts separated by `:` | a part can't contain `:`, not even with quotes |

If a value is invalid, the default is used. The problem is logged and [shown](#notifications).
Numbers are not limited to the ranges in this document. Values outside of them are used as they are and can give broken images.

### Saving

`Save` in the [overlay](../README.md#overlay) writes these options:

- the settings of the effects that were changed
- `effects`, if effects from "More effects" were turned on. They are added to the end of the list.
- `disabledEffects`, the effects in `effects` that are turned off
- `enableOnLaunch`, the state of `Effects active`, also if it was changed with the `toggleKey`

Only options that were changed are written. Everything else in the file stays as it is, like comments and the order.

The changes only affect the program that is running. They are written to its [profile](#profiles). If there is none yet, it is created as a changed copy of the
config file that was loaded, and used from then on. The global and the system-wide files are never changed, use an editor for that.

If the file in `VKBASALT_CONFIG_FILE` or a `vkBasalt.conf` in the working directory was loaded, it is changed instead, because it has precedence over the profile.
If the file is a symlink, its target is changed. The overlay shows an error if it is read-only or a system-wide file.

`disabledEffects` contains names. So an effect that is used more than once, e.g. `effects = cas:cas`, can only be saved as turned off if all of its uses are off.

## General options

None of these can be changed directly in the overlay. `effects`, `disabledEffects` and `enableOnLaunch` are updated by `Save`.
A restart of the game is needed after changing them in the file.

| Option | Type | Default | |
| --- | --- | --- | --- |
| `effects` | list | empty | The effects to use, from left to right. Without any, the image isn't changed until one is turned on in the overlay. Names are explained in [Available effects](#available-effects). The same effect can be used more than once, e.g. `smaa:smaa:cas`. Every use needs graphics memory for a set of images in the size of the window. |
| `autoActivate` | bool | `True` | Whether vkBasalt is active in every program that uses Vulkan, see [below](#autoactivate). |
| `disabledEffects` | list | empty | Effects that are turned off at the start. They have to be in `effects` as well. In contrast to effects that are not in `effects`, they are already loaded, so they can be turned on without a stutter, and they have a fixed position in the order. |
| `enableOnLaunch` | bool | `True` | Whether the effects are active at the start. With `False` the image isn't changed until the `toggleKey` is pressed or `Effects active` is checked in the overlay. |
| `toggleKey` | key | `Home` | Turns all effects off and on again. |
| `overlayKey` | key | `End` | Opens and closes the overlay. |
| `overlayBlockInput` | bool | `True` | Keeps mouse and keyboard input away from the game while the overlay is open. This has [limits](../README.md#input-while-the-overlay-is-open). |
| `depthCapture` | string | `off` | `on` gives ReShade shaders access to the depth buffer. All other values mean off, also `True`. Experimental, see below. |
| `reshadeTexturePath` | string | empty | The directory with the textures of the ReShade shaders. |
| `reshadeIncludePath` | string | empty | The directory with the ReShade shaders. It is used for `#include` and to find [available effects](#available-effects). Only one directory is possible. |
| `lutFile` | string | empty | The file for the effect [lut](#lut). |

These names are reserved. Neither shaders nor their variables can use them.

### autoActivate

| `autoActivate` | `ENABLE_VKBASALT` | `DISABLE_VKBASALT` | vkBasalt |
| --- | --- | --- | --- |
| `True` | any or not set | not set | active |
| `False` | exactly `1` | not set | active |
| `False` | something else or not set | not set | does nothing |
| `True` or `False` | any or not set | any value | not even loaded |

If it does nothing, everything is passed on unchanged. There are no effects, no overlay and no keys, so it can't be activated while the program is running.
In contrast, `enableOnLaunch = False` only turns the effects off at the start.

### Keys

`toggleKey` and `overlayKey` take the name of an X11 keysym. That are the names in
[keysymdef.h](https://gitlab.freedesktop.org/xorg/proto/xorgproto/-/blob/master/include/X11/keysymdef.h) without `XK_`, and `xev` shows the name of a pressed key.

| Keys | Names |
| --- | --- |
| function keys | `F1` to `F12` |
| letters and digits | `a`, `1` |
| navigation | `Home`, `End`, `Page_Up`, `Page_Down`, `Insert`, `Delete`, `Up`, `Down`, `Left`, `Right` |
| others | `Escape`, `Tab`, `Return`, `BackSpace`, `space`, `Print`, `Pause`, `Scroll_Lock`, `Menu` |
| number pad | `KP_0` to `KP_9`, `KP_Add`, `KP_Subtract`, `KP_Multiply`, `KP_Divide`, `KP_Enter` |
| modifiers | `Shift_L`, `Shift_R`, `Control_L`, `Control_R`, `Alt_L`, `Alt_R`, `Super_L` |
| symbols | `minus`, `plus`, `comma`, `period`, `grave`, `backslash` |

- The case matters: `home`, `PageUp` and `Enter` don't exist.
- With an unknown name, the key does nothing and the problem is logged and [shown](#notifications). To turn a key off without that, use `VoidSymbol`.
- Combinations like `Control+F1` are not possible. The key also works while others are held.
- The number pad has the same keys for `KP_7` and `KP_Home`, so Num Lock doesn't matter.
- Keys work even if another window has the focus.
- The game receives the key as well. Better use one that it doesn't need.
- This needs X11 or XWayland. Without it the keys do nothing and the overlay can't be opened.

### depthCapture

With `depthCapture = on`, shaders for things like ambient occlusion or depth of field can read the depth buffer. It is not finished:

- vkBasalt uses the first depth buffer that the game has created and still exists. That is often the wrong one.
- Depth buffers with multisampling are not supported.
- It can cause wrong images or crashes, mostly on hardware that isn't from NVIDIA.

With `off`, these shaders get the colors of the image instead of the depth. They run, but the result is wrong.

## Available effects

The overlay shows the effects from `effects`, and in "More effects" all others that exist:

1. The [built-in effects](#built-in-effects). `lut` only if `lutFile` is an existing file.
2. Shaders that have their own option, `name = /path/to/shader.fx`.
3. All `.fx` files in `reshadeIncludePath`. Their name is the file name without `.fx`, e.g. `Vibrance` for `Vibrance.fx`.

All of these names can also be used in `effects` and `disabledEffects`.

"More effects" are turned off at the start and don't cost anything until they are used. When one is turned on, it is loaded, which causes a short stutter.
After it is turned off, it stays in memory until another one is loaded, so it can be turned on again without a stutter. They run after the ones from `effects`, in the order in which they are listed. For another order, save them and
change `effects` in the config file.

Good to know:

- Shaders are searched once when the game starts, in `reshadeIncludePath` and up to 4 levels of its subdirectories. Hidden directories and symlinks to directories
  are skipped, symlinks to files are followed. The search stops after 10000 files and directories with a warning.
- If there are several files with the same name, the one that is closest to `reshadeIncludePath` is used. An option in the config has precedence.
- A file that already has its own option isn't listed a second time under its file name.
- Shaders can't use the names of built-in effects or [reserved options](#general-options), or names with `:` or `"`.
- A shader file with another extension than `.fx` needs its own option and has to be in `effects`.
- If an effect can't be loaded, e.g. because of an error in the shader or a missing texture, it is turned off, or passed through if it is in `effects`.
  The reason is shown in the overlay, in a [notification](#notifications) and in the log, and the game keeps running.
- If there is not enough graphics memory, the effect is turned off as well.
- With a graphics driver that can't read from the images of the swapchain, "More effects" are not available. This is very rare. The effects from `effects` still work.

## Built-in effects

All options in this section can be changed in the overlay, except for `lutFile`. The ranges are the ones of its sliders.
If an effect is used more than once, all uses share the options.

### cas

Contrast Adaptive Sharpening by AMD. It sharpens less where the contrast is already high. Cheap, one pass.

| Option | Type | Default | Range | |
| --- | --- | --- | --- | --- |
| `casSharpness` | float | `0.4` | -1 to 1 | Higher values are sharper, but cause more artefacts. `0` still sharpens, negative values are even softer. Values above `1` break the image at some point. |

### dls

Denoised Luma Sharpening by NVIDIA. It sharpens only the brightness and tries not to sharpen noise. Cheap, one pass.
It is an alternative to `cas`, there is no need for both.

| Option | Type | Default | Range | |
| --- | --- | --- | --- | --- |
| `dlsSharpness` | float | `0.5` | 0 to 1 | Higher values are sharper, but cause more artefacts. `0` still sharpens a bit. |
| `dlsDenoise` | float | `0.17` | 0 to 1 | Higher values sharpen film grain and noise less, but also fine details. |

### fxaa

Fast Approximate Anti-Aliasing by NVIDIA. It smooths edges and blurs the image a bit. Cheap, one pass.

| Option | Type | Default | Range | |
| --- | --- | --- | --- | --- |
| `fxaaQualitySubpix` | float | `0.75` | 0 to 1 | Removes aliasing that is smaller than a pixel. Higher values are softer, `0` turns this part off. `0.5` is a sharper alternative. |
| `fxaaQualityEdgeThreshold` | float | `0.125` | 0 to 0.5 | The contrast that is needed to detect an edge. Lower values find more edges, but are slower. `0.333` is fast, `0.063` is more than needed. |
| `fxaaQualityEdgeThresholdMin` | float | `0.0312` | 0 to 0.1 | Edges in areas that are darker than this are skipped. Higher values are faster. The brightness is taken from the green channel, so lower it if edges in red or blue areas are missed. |

### smaa

Enhanced Subpixel Morphological Anti-Aliasing. It gives better results than `fxaa` and keeps the image sharper.
More expensive, it uses three passes and two additional sets of images.

| Option | Type | Default | Range | |
| --- | --- | --- | --- | --- |
| `smaaEdgeDetection` | string | `luma` | `luma`, `color` | `color` might catch more edges, but is more expensive. All other values mean `luma`. |
| `smaaThreshold` | float | `0.05` | 0 to 0.5 | The contrast that is needed to detect an edge. Lower values find more edges, but are slower. `0.1` catches most of the visible edges. |
| `smaaMaxSearchSteps` | int | `32` | 0 to 112 | How far horizontal and vertical edges are followed. Higher values are better for long edges, but slower. Presets of SMAA: low 4, medium 8, high 16, ultra 32. |
| `smaaMaxSearchStepsDiag` | int | `16` | 0 to 20 | The same for diagonal edges. Presets: low and medium 0, high 8, ultra 16. |
| `smaaCornerRounding` | int | `25` | 0 to 100 | How much sharp corners are rounded. |

### deband

Removes visible steps in color gradients, like a sky, by smoothing similar pixels and adding a slight dithering. One pass, the cost depends on `debandIterations`.

| Option | Type | Default | Range | |
| --- | --- | --- | --- | --- |
| `debandAvgdiff` | float | `3.4` | 0.1 to 20 | How much a pixel can differ from the average of the surrounding ones to be smoothed. |
| `debandMaxdiff` | float | `6.8` | 0.1 to 20 | How much it can differ from a single one of them. |
| `debandMiddiff` | float | `3.3` | 0.1 to 20 | How much it can differ from the average of two opposite ones. |
| `debandRange` | float | `16` | 0 to 64 | How far away the compared pixels can be, in pixels. Higher values remove wider bands. |
| `debandIterations` | int | `4` | 1 to 16 | Higher values look further away and are less strict, but are slower. |

Higher differences remove more banding, but also more details. They must not be `0`. With `debandIterations = 0`, only the dithering is left.

### lut

Changes the colors with a color lookup table. Cheap, one pass.

| Option | Type | Default | |
| --- | --- | --- | --- |
| `lutFile` | string | empty | The path of the table. It can't be changed in the overlay. |

The type of the file is decided by its path. If it contains `.cube` or `.CUBE` (but not `.Cube`), it is read as a cube file, otherwise as an image.

**Images** can be PNG or another common type like BMP or TGA. JPEG works, but its compression changes the colors.

- The width has to be the square of the height, e.g. 1024x32 or 256x16, and the height 2 to 256.
- The image is a row of square tiles. In every tile, red increases from left to right and green from top to bottom. Blue increases from tile to tile.

**Cube files** are used by many video and photo editors.

- They need a line `LUT_3D_SIZE` with 2 to 256 before the colors. One-dimensional tables (`LUT_1D_SIZE`) are not supported.
- There is one color per line with three numbers, separated by spaces or tabs. Red changes fastest, then green, then blue.
- The numbers are the new colors and have to be 0 to 1, values outside of that are limited to it.
- `DOMAIN_MIN` and `DOMAIN_MAX` with three numbers each, or `LUT_3D_INPUT_RANGE` with a minimum and a maximum for all channels, are the range of the original colors that the table covers. Without them, it is 0 to 1. Colors outside of the range get the values from the border of the table. The maximum has to be greater than the minimum.
- Tables with colors in the units of the domain are supported too, e.g. both from 0 to 255. If the domain has a maximum above 2 and the table a number above 2, the table covers the original colors from 0 to 1, and its numbers are scaled from the domain to 0 to 1.
- `TITLE`, comments with `#` at the beginning of a line and all other lines with text are ignored.

The colors are stored with 8 bits per channel. If the file can't be used, the reason is shown in the overlay, in a [notification](#notifications) and in the log.

## ReShade shaders

Shaders for ReShade are used as described in [Available effects](#available-effects). The two paths are usually these:

```ini
reshadeTexturePath = /home/user/reshade-shaders/Textures
reshadeIncludePath = /home/user/reshade-shaders/Shaders
```

[vkBasalt_reshade](https://github.com/martin-kuenzel/vkBasalt_reshade) downloads collections of shaders and creates a matching config.

A shader that isn't in `reshadeIncludePath`, or should have another name, needs its own option. This also allows to use the same shader file with two names:

```ini
effects = sharp:Vibrance
sharp = /home/user/other-shaders/LumaSharpen.fx
```

- `#include` looks in the directory of the file first, then in `reshadeIncludePath`. Shaders from subdirectories often need headers like `ReShade.fxh`, which has to be directly in `reshadeIncludePath`.
- Names of textures are relative to `reshadeTexturePath`, its subdirectories are not searched. Upper and lower case matter, in contrast to Windows. PNG, JPEG, BMP, TGA and DDS are supported.
- Only the first technique of a shader is used. If a shader has several and they depend on each other, it doesn't work.
- Compute shaders are not supported.
- [vkbasalt-shader-check](shader-check.md) finds out which shaders work.

### Options of shaders

The variables of a shader can be set with their name, which is not always the label that ReShade shows:

```hlsl
uniform float Strength < ui_min = 0.0; ui_max = 1.0; > = 0.5;
```

```ini
Strength = 0.7
```

| Variable | Value in the config | In the overlay |
| --- | --- | --- |
| `bool` | bool | yes |
| `int`, `uint` | int, up to 2147483647 | yes |
| `int` with a list of choices (`ui_items`) | the number of the choice, starting at 0 | yes |
| `float` | float | yes |
| vectors and matrices, like `float3` for a color | one float, all components get this value | no |
| with a `source` that ReShade fills, see [below](#runtime-values) | not possible | no |
| without an initial value | not possible, they are 0 | no |

- The default is the initial value in the shader. It is also used if the value in the config is invalid.
- `ui_min` and `ui_max` are only the limits of the slider, the config can contain other values. `ui_label` and `ui_tooltip` are shown in the overlay.
- Variables with `hidden = true` are not shown in the overlay, but can be set in the config.
- All options share the same names. If two shaders have a variable `Strength`, both get the value from the config. The same goes for a variable that is called like an option of a built-in effect.
- If the option with that name is the path of a shader, e.g. `Vibrance = /path/Vibrance.fx`, the variable `Vibrance` keeps its default and isn't shown in the overlay. This can't happen with shaders that are found in `reshadeIncludePath` and have no option.
- Preprocessor macros and `static const` variables can't be set. For them you have to edit the shader.
- Uniform arrays with initial values can't be compiled.

### Runtime values

Variables with these `source` annotations and no initial value are updated every frame:

| `source` | Value |
| --- | --- |
| `frametime` | milliseconds since the last frame |
| `framecount` | number of frames |
| `date` | year, month, day and seconds since midnight |
| `timer` | milliseconds since the effect was loaded |
| `pingpong` | moves between `min` and `max` with the speed `step`, also uses `smoothing` |
| `random` | a whole number from `min` to `max` |
| `key`, `mousebutton` | not implemented, always false |
| `mousepoint`, `mousedelta` | not implemented, always 0 |
| `bufready_depth` | not implemented, always false, also with `depthCapture` |

With other sources, like `overlay_open`, the variable is 0.
If a variable has a `source` and an initial value, it keeps the initial value and can be set in the config like others.

### Macros

These are defined for all shaders:

| Macro | Value |
| --- | --- |
| `__RESHADE__` | 2147483647, so that every check for a minimum version succeeds |
| `__RESHADE_PERFORMANCE_MODE__` | 1 |
| `__RENDERER__` | 0x20000, which means Vulkan |
| `BUFFER_WIDTH`, `BUFFER_HEIGHT` | size of the image in pixels |
| `BUFFER_RCP_WIDTH`, `BUFFER_RCP_HEIGHT` | 1 divided by the size |
| `BUFFER_COLOR_DEPTH`, `BUFFER_COLOR_BIT_DEPTH` | 10 for swapchains with 10 bits per channel, otherwise 8 |

Others that ReShade defines are missing, e.g. `__VENDOR__`, `__DEVICE__`, `__APPLICATION__` and `BUFFER_COLOR_SPACE`.

## Environment variables

They have to be set for the game, see [Usage](../README.md#usage).

| Variable | Values | Default | |
| --- | --- | --- | --- |
| `ENABLE_VKBASALT` | `1` | not set | Activates vkBasalt despite [`autoActivate = False`](#autoactivate). Other values like `0` or `true` are ignored, and without that option it isn't needed. |
| `DISABLE_VKBASALT` | any | not set | vkBasalt isn't loaded if this is set, even with `ENABLE_VKBASALT=1`. The value doesn't matter, so use `env -u DISABLE_VKBASALT` or `unset` to remove it. |
| `VKBASALT_CONFIG_FILE` | path | not set | The config file to use. If it can't be read, that is [shown](#notifications) and the [other locations](#locations) are tried. |
| `VKBASALT_LOG_LEVEL` | `trace`, `debug`, `info`, `warn`, `error`, `none` | `warn` | The least important messages that are logged. Other values mean `warn`. `info` adds the used config file and its options. |
| `VKBASALT_LOG_FILE` | path, `stderr` or `stdout` | `stderr` | Where the log goes. The file is created with the first message, an old one is overwritten then. If it can't be created, `stderr` is used. |
| `VKBASALT_NOTIFY` | `0` | not set | Turns the [notifications](#notifications) off. Other values are ignored. |
| `XDG_CONFIG_HOME` | path | `~/.config` | Directory of the config file and the profiles, see [Locations](#locations). |
| `XDG_DATA_HOME` | path | `~/.local/share` | Directory of the legacy config file. The Vulkan loader also searches layers there. |
| `HOME` | path | set by the system | Used if the two above are not set. |
| `DISPLAY` | X11 display | set by the system | Needed for the keys and the overlay. Without it, or if there is no connection to the X server, vkBasalt only applies the effects. |

`DISABLE_VKBASALT` is read by the Vulkan loader, the others by vkBasalt. The loader ignores layers in the home directory if the game has special privileges, like setuid or capabilities.

To find a problem, a log file with more details is helpful:

```
VKBASALT_LOG_LEVEL=debug VKBASALT_LOG_FILE=/tmp/vkBasalt.log yourgame
```

Launchers and games often consist of several processes. Every process that uses Vulkan and has something to log starts the log file again, so use the output on the terminal if messages seem to be missing.

## Notifications

Problems never affect the program. Effects that don't work are skipped, and if nothing else is possible the original image is shown.
The user is told about it: the problem is logged as an error, and shown as a desktop notification that contains the name of the program.

- Every problem is only shown once per process. After three of them there is one more notification that points to the log, which contains all problems.
- Effects that are turned off don't cause notifications. For changes in the overlay, the reason is only shown there and in the log.
- They need a session bus with a notification service, which every common desktop has, and the program `notify-send` (libnotify) or `gdbus` (GLib) in `PATH`. If something is missing, the problems are only logged.
- In sandboxes and containers, like the ones of Flatpak and Steam, one of these programs and the session bus have to be available inside.
- `VKBASALT_NOTIFY=0` turns them off, the log stays the same.
- `VKBASALT_LOG_LEVEL` doesn't matter for them, even with `none` they are shown.
