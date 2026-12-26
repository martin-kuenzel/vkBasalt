# Checking shaders

`vkbasalt-shader-check` finds out whether ReShade shaders work with this version of vkBasalt on this machine. It is installed together with the library and doesn't need a window, a game or a config file.

```
vkbasalt-shader-check --include-path ~/reshade-shaders/Shaders --texture-path ~/reshade-shaders/Textures ~/reshade-shaders/Shaders/*.fx
```

[vkBasalt_reshade](https://github.com/martin-kuenzel/vkBasalt_reshade) uses it to leave out shaders that don't work.

## Options

| Option | |
| --- | --- |
| `--include-path DIR` | like [`reshadeIncludePath`](configuration.md#reshade-shaders), without it only files next to the shader can be included |
| `--texture-path DIR` | like [`reshadeTexturePath`](configuration.md#reshade-shaders) |
| `--timeout SECONDS` | time limit for every shader, 30 by default |
| `--no-render` | only compile the shaders, without using the graphics driver |
| `--help`, `--version` | |

Use `--` before the files if the name of one starts with `-`.

## Output

One line per file on the standard output, in the same order as the arguments, with a tab between the columns:

```
Shaders/Clarity.fx	ok	
Shaders/Compare.fx	failed	the shader needs more than one technique, that is not supported
Shaders/Flair.fx	failed	crashed while being rendered (signal 11)
```

The reason is the same as in the overlay. Control characters in file names are replaced by `?`. Everything else is written to stderr, for example the used graphics card, or this if there is none:

```
note: no Vulkan device found, the shaders were only compiled
```

| Exit code | |
| --- | --- |
| 0 | all files were checked, even if some of them failed |
| 1 | The check itself didn't work, e.g. because the graphics driver couldn't be started. The files that couldn't be checked have no line, stderr contains the reason. |
| 2 | wrong usage, or the directory for an option doesn't exist |

`VKBASALT_LOG_LEVEL=warn` additionally shows all messages of the shader compiler, see [environment variables](configuration.md#environment-variables).

## How it works

- Every shader has its own process. It is compiled, and then rendered to an image with 1920x1080 for a few frames, with the same code that is used in games. If it crashes, hangs or needs more than 4 GiB of memory (or half of the RAM if that is less), only this shader fails.
- Up to four shaders are rendered at the same time. One that fails while it is rendered is checked again on its own afterwards, because the reason could have been another shader, e.g. if the graphics card had to be reset. A shader that hangs therefore takes twice the time limit.
- Dedicated graphics cards are preferred, then integrated ones, and software rendering is used if there is nothing else. The result is only valid for that graphics card and driver.

## Limits

- It only finds out if a shader runs, not if the picture looks right.
- The shaders are checked with their default settings, one at a time, and without a depth buffer.
- The resolution and the color format of a game can be different. For example a shader could need too much memory only in 4K.
- A shader that makes the whole system hang can't be stopped by a program.
