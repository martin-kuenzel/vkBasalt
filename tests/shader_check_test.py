#!/usr/bin/env python3
"""Tests vkbasalt-shader-check without a graphics driver: shader_check_test.py PROGRAM DIRECTORY_OF_THE_SHADERS"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

program, shaders = map(os.path.abspath, sys.argv[1:])
errors = 0


def check(name, actual, expected):
    global errors
    if actual != expected:
        errors += 1
        print(f"FAILED {name}\n  expected: {expected}\n  actual:   {actual}")


def run(*args, render=False):
    options = [] if render else ["--no-render"]
    process = subprocess.run([program, *options, *args], stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
    return process.returncode, process.stdout, process.stderr.decode()


def line(file, reason=None):
    return os.fsencode(file) + (b"\tok\t\n" if reason is None else b"\tfailed\t" + reason.encode() + b"\n")


def get_children(pid):
    children = []
    for entry in os.listdir("/proc"):
        try:
            with open(f"/proc/{entry}/stat", "rb") as file:
                fields = file.read().rpartition(b")")[2].split()
            if entry.isdigit() and int(fields[1]) == pid and fields[0] != b"Z":
                children.append(int(entry))
        except OSError:
            pass
    return children


def run_with_signal(file, signal_number, to_child=True):
    """Sends a signal as soon as the shader is being compiled"""
    process = subprocess.Popen([program, "--no-render", "--timeout", "30", file], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    end = time.monotonic() + 20
    while not (children := get_children(process.pid)) and time.monotonic() < end:
        time.sleep(0.01)
    time.sleep(0.2)
    os.kill(children[0] if to_child else process.pid, signal_number)
    output = process.communicate(timeout=60)[0]
    return process.returncode, output, children[0]


with tempfile.TemporaryDirectory() as directory:
    # all kinds of results, in the order of the arguments
    reasons = {
        "good.fx": None,
        "syntax_error.fx": "line 5: error X3004: undeclared identifier or no matching intrinsic overload for 'missing_function'",
        "missing_texture.fx": "can't find the texture missing.png",
        "no_technique.fx": "the shader has no technique",
        "two_techniques.fx": "the shader needs more than one technique, that is not supported",
        "missing.fx": f"can't find the shader file {shaders}/missing.fx",
    }
    files = [f"{shaders}/{name}" for name in reasons]
    expected = b"".join(line(file, reason) for file, reason in zip(files, reasons.values()))
    code, output, messages = run(*files)
    check("exit code", code, 0)
    check("results", output, expected)
    check("messages", messages, "")
    check("one file", run(files[0])[:2], (0, line(files[0])))
    check("same file twice", run(files[1], files[0], files[0])[1], line(files[1], reasons["syntax_error.fx"]) + 2 * line(files[0]))

    # the paths
    shutil.copy(f"{shaders}/good.fx", f"{directory}/good.fx")
    shutil.copy(f"{shaders}/missing_texture.fx", f"{directory}/texture.fx")
    with open(f"{directory}/missing.png", "wb") as file:
        file.write(b"P6 2 2 255\n" + bytes(12))  # stb_image also reads PPM
    check("no include path", run(f"{directory}/good.fx")[1].split(b"\t")[1], b"failed")
    check("include path", run("--include-path", shaders, f"{directory}/good.fx")[1], line(f"{directory}/good.fx"))
    check("texture path", run("--include-path", shaders, "--texture-path", directory, f"{directory}/texture.fx")[1], line(f"{directory}/texture.fx"))

    # file names
    names = [b"with space.fx", b"-dash.fx", b"quote'\"$(x)%s.fx", "\u00fcml\u00e4ut.fx".encode(), b"invalid\xff.fx", b"tab\tname.fx"]
    for name in names:
        shutil.copy(f"{shaders}/good.fx", os.path.join(os.fsencode(directory), name))
    process = subprocess.run([program, "--no-render", "--include-path", shaders, "--", *names], cwd=directory, capture_output=True, timeout=60)
    check("file names", process.stdout, b"".join(name.replace(b"\t", b"?") + b"\tok\t\n" for name in names))
    # the compiler doesn't support line breaks in file names, but there still has to be only one line
    check("line break", run(f"{directory}/line\nbreak.fx")[1].split(b"\t")[:2] + [run(f"{directory}/line\nbreak.fx")[1].count(b"\n")],
          [os.fsencode(f"{directory}/line?break.fx"), b"failed", 1])
    with open(f"{directory}/control.fx", "wb") as file:
        file.write(b'#error "a\tb\x1b[1m\xff\xc2\x9b"\n')
    output = run(f"{directory}/control.fx")[1]
    check("control characters", (output.count(b"\t"), output.count(b"\n"), any(b < 32 and b not in b"\t\n" for b in output)), (2, 1, False))
    output.decode()

    # a shader that never gets done, because every macro doubles the size
    endless = f"{directory}/endless.fx"
    with open(endless, "w") as file:
        file.write("#define A0 x x\n" + "".join(f"#define A{i} A{i - 1} A{i - 1}\n" for i in range(1, 99)) + "A98\n")
    check("timeout", run("--timeout", "1", endless)[:2], (0, line(endless, "took longer than 1 second")))
    check("crash", run_with_signal(endless, signal.SIGSEGV)[:2], (0, line(endless, "crashed while being compiled (signal 11)")))
    # e.g. by the system because there is not enough memory, that is not the fault of the shader
    check("killed", run_with_signal(endless, signal.SIGKILL)[:2], (1, b""))
    for number in (signal.SIGINT, signal.SIGTERM, signal.SIGKILL):
        code, output, child = run_with_signal(endless, number, to_child=False)
        end = time.monotonic() + 5
        while (alive := os.path.exists(f"/proc/{child}")) and time.monotonic() < end:
            with open(f"/proc/{child}/stat") as file:
                if file.read().rpartition(")")[2].split()[0] == "Z":  # nobody waits for it in some containers
                    alive = False
                    break
            time.sleep(0.01)
        check(f"stopped with signal {number}", (code, output, alive), (-number, b"", False))

    # no driver, the shaders are still compiled
    os.environ.update(VK_DRIVER_FILES=f"{directory}/none.json", VK_ICD_FILENAMES=f"{directory}/none.json")
    check("no device", run(files[0], files[3], render=True),
          (0, line(files[0]) + line(files[3], reasons["no_technique.fx"]), "note: no Vulkan device found, the shaders were only compiled\n"))

    # usage
    check("version", (run("--version")[0], run("--version")[1].split()[0]), (0, b"vkbasalt-shader-check"))
    check("help", (run("--help")[0], run("--help")[1].startswith(b"Usage: ")), (0, True))
    for args in ([], ["--unknown", files[0]], ["--timeout"], ["--timeout", "0", files[0]], ["--timeout", "1s", files[0]],
                 ["--include-path", f"{directory}/none", files[0]]):
        code, output, messages = run(*args)
        check(f"usage {args}", (code, output, "Usage: " in messages), (2, b"", True))

    check("temporary files", sorted(name for name in os.listdir(directory) if not name.endswith((".fx", ".png"))), [])

print("all tests passed" if not errors else f"{errors} tests failed")
sys.exit(errors != 0)
