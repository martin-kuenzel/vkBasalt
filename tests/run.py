#!/usr/bin/env python3
"""Runs the test client with vkBasalt in an isolated environment and checks what the user gets to see.

usage: run.py --list
       run.py BUILD_ROOT CASE

Every case consists of a vkBasalt config, environment variables and the expected outcome, see CASES.
The layers are stacked like this: client -> vkBasalt -> probe -> [validation] -> driver
Exits with 77 (skipped) when the system can't run the client even without vkBasalt.
"""

import glob
import html
import json
import os
import re
import resource
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field

SKIP = 77
CLIENT_FAILED = 3  # the client got an error from vulkan and exited in an orderly way
TIMEOUT = 20       # seconds until a run of the client counts as hanging
NOTIFY_TIMEOUT = 3  # seconds to wait for an asynchronous notification
NOTIFY_HANG = 30   # seconds a hanging notify-send takes, longer than TIMEOUT
KEY_FRAME = 2      # the client presses the key before this frame
MAX_NOTIFICATIONS = 4  # the last one points to the log
VALIDATION_LAYER = "VK_LAYER_KHRONOS_validation"

# Files the configs can refer to with {dir}/name. All the working effects invert the colours, which proves that
# they are really applied.
INVERT_CUBE = "LUT_3D_SIZE 2\n" + "".join(
    f"{1 - r}.0 {1 - g}.0 {1 - b}.0\n" for b in (0, 1) for g in (0, 1) for r in (0, 1))
INVERT_FX = """
texture backBuffer : COLOR;
sampler backBufferSampler { Texture = backBuffer; };
void vertex(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 coord : TEXCOORD)
{
    coord = float2(id == 2 ? 2.0 : 0.0, id == 1 ? 2.0 : 0.0);
    position = float4(coord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 invert(float4 position : SV_Position, float2 coord : TEXCOORD) : SV_Target
{
    return float4(1.0 - tex2D(backBufferSampler, coord).rgb, 1.0);
}
technique Invert { pass { VertexShader = vertex; PixelShader = invert; } }
"""
FILES = {
    "invert.cube": INVERT_CUBE,
    "malformed.cube": "LUT_3D_SIZE two\nfoo bar\n0.0 zero\n1\n",
    "truncated.cube": INVERT_CUBE[:40],
    "empty.cube": "",
    "huge.cube": "LUT_3D_SIZE 100000\n0.0 0.0 0.0\n",
    "garbage.png": "this is not a png",
    "invert.fx": INVERT_FX,
    "broken.fx": "technique { this does not compile",
}

RESHADE = "reshadeIncludePath = {dir}\nreshadeTexturePath = {dir}\n"
INVERT = "effects = lut\nlutFile = {dir}/invert.cube\n"


@dataclass
class Case:
    config: str = "effects = cas\n"  # None: there is no config file
    profile: str = None  # config file for the client only
    args: list = field(default_factory=list)  # for the client
    env: dict = field(default_factory=dict)  # None unsets a variable
    fault: str = None  # call that fails, see probe_layer.c
    inverted: bool = False  # the presented colours are inverted, i.e. the effect is active
    recovers: bool = False  # the effect is only active after the recreation of the swapchain
    toggles: bool = False  # the client presses the toggleKey
    overlay: bool = False  # the client opens the overlay, which covers the tested pixel
    presents: bool = True  # frames are compared with what the client rendered
    problem: bool = False  # expect an error on stderr and as notification, None: don't care
    popup: bool = None  # expect a notification, defaults to problem
    error: str = ""  # regex the error on stderr has to match
    log: str = ""  # regex stderr has to match
    no_log: str = None  # regex stderr must not match
    notifier: str = "notify-send"  # name of the fake program that shows notifications, None: there is none
    notifier_hangs: bool = False
    exit_codes: tuple = (0,)
    memory_limit: int = None
    xvfb: bool = False
    unmodified: bool = False  # the create infos are the same as without vkBasalt
    validation: bool = False  # no validation errors that don't occur without vkBasalt too


def problem(config="effects = cas\n", **kwargs):
    return Case(config, problem=True, **kwargs)


def passive(config="", env=None, **kwargs):
    """vkBasalt is loaded, but does nothing except for a message in the log"""
    return Case(INVERT + "depthCapture = on\nautoActivate = false\n" + config, env={"VKBASALT_LOG_LEVEL": "info", **(env or {})},
                log=r"vkBasalt info: .*inactive.*autoActivate", unmodified=True, **kwargs)


TRACE = {"VKBASALT_LOG_LEVEL": "trace"}
DEBUG = {"VKBASALT_LOG_LEVEL": "debug"}
INVALID_OPTION = "effects = cas\ncasSharpness = sharp\n"
DISABLE = {"DISABLE_VKBASALT": "1"}

CASES = {
    # the test setup itself
    "selftest-fault": Case(env=DISABLE, fault="vkCreateDevice:1", presents=False, exit_codes=(CLIENT_FAILED,)),
    # activation
    "autoactivate": Case(INVERT, inverted=True),
    "autoactivate-trace": Case(env=TRACE, log=r"vkBasalt trace: vkCreateInstance"),
    "autoactivate-legacy-env": Case(INVERT, env={"ENABLE_VKBASALT": "1"}, inverted=True),
    "disabled": Case(INVERT, env={**TRACE, **DISABLE}, no_log="vkBasalt"),
    "disabled-despite-enable": Case(INVERT, env={**TRACE, **DISABLE, "ENABLE_VKBASALT": "1"}, no_log="vkBasalt"),
    "autoactivate-true": Case(INVERT + "autoActivate = true\n", inverted=True),
    "autoactivate-invalid": problem(INVERT + "autoActivate = maybe\n", inverted=True, error="autoActivate"),
    "autoactivate-off": passive(),
    "autoactivate-off-api-none": passive(args=["--api", "none"]),
    "autoactivate-off-features2": passive(args=["--features2"]),
    "autoactivate-off-enable-0": passive(env={"ENABLE_VKBASALT": "0"}),
    "autoactivate-off-broken-effect": passive("effects = foo:lut\nlutFile = {dir}/missing.png\ntoggleKey = NoSuchKey\n"),
    "autoactivate-off-enabled": Case(INVERT + "autoActivate = false\n", env={"ENABLE_VKBASALT": "1"}, inverted=True),
    "autoactivate-off-disabled": Case(INVERT + "autoActivate = false\n", env={**TRACE, **DISABLE, "ENABLE_VKBASALT": "1"}, no_log="vkBasalt"),
    # kinds of applications
    "api-1.0": Case(INVERT, args=["--api", "1.0"], inverted=True),
    "api-1.4": Case(INVERT, args=["--api", "1.4"], inverted=True),
    "api-none": Case(INVERT, args=["--api", "none"], inverted=True),
    "features2": Case(INVERT, args=["--features2"], inverted=True),
    "compute": Case(args=["--compute"], env=TRACE, log=r"vkBasalt trace: vkCreateDevice"),
    "compute-features2": Case(args=["--compute", "--features2"], env=TRACE, log=r"vkBasalt trace: vkCreateDevice"),
    # config file
    "no-config": Case(None, env=DEBUG, log="effect count: 0", no_log="creating effect"),
    "profile": Case(None, profile=INVERT, inverted=True),
    "profile-overrides-global": Case("autoActivate = false\n", profile=INVERT, inverted=True),
    "profile-without-effects": Case(INVERT, profile="casSharpness = 0.5\n"),
    "profile-autoactivate-off": Case(INVERT, profile="autoActivate = false\n", unmodified=True),
    "no-home": Case(None, env={"HOME": None, "XDG_CONFIG_HOME": None, "XDG_DATA_HOME": None}),
    "config-nonexistent": problem(None, env={"VKBASALT_CONFIG_FILE": "{dir}/nonexistent.conf"}, error=r"nonexistent\.conf"),
    "config-directory": problem(None, env={"VKBASALT_CONFIG_FILE": "{dir}"}),
    "effects-empty": Case("effects =\n", env=DEBUG, log="effect count: 0", no_log="creating effect"),
    "effects-only-separators": Case("effects = ::\n", problem=None),
    "option-invalid-float": problem(INVALID_OPTION, error="casSharpness"),
    "option-invalid-int": problem("effects = smaa\nsmaaMaxSearchSteps = many\n", error="smaaMaxSearchSteps"),
    "option-invalid-bool": problem("effects = cas\nenableOnLaunch = maybe\n", error="enableOnLaunch"),
    "togglekey-invalid": problem("effects = cas\ntoggleKey = NoSuchKey\n", error="(?i)key"),
    # effects
    **{f"effect-{name}": Case(f"effects = {name}\n", env=DEBUG, log=f"creating effect {name}")
       for name in ("cas", "fxaa", "smaa", "deband", "dls")},
    "effect-chain": Case("effects = smaa:lut:cas\nlutFile = {dir}/invert.cube\n", inverted=True),
    "effect-reshade": Case("effects = invert\ninvert = {dir}/invert.fx\n" + RESHADE, inverted=True),
    "effect-reshade-without-paths": Case("effects = invert\ninvert = {dir}/invert.fx\n", inverted=True),
    "effect-disabled-on-launch": Case(INVERT + "enableOnLaunch = false\n"),
    "effect-disabled": Case(INVERT + "disabledEffects = lut\n"),
    "effect-disabled-broken": Case("effects = foo:cas\ndisabledEffects = foo\n", problem=None, popup=False),
    # broken effects
    "reshade-missing-file": problem("effects = foo\nfoo = {dir}/missing.fx\n" + RESHADE, error=r"missing\.fx|foo"),
    "reshade-unknown-name": problem("effects = foo\n", error="foo"),
    "reshade-uncompilable": problem("effects = foo\nfoo = {dir}/broken.fx\n" + RESHADE, error=r"broken\.fx|foo"),
    "mix-valid-first": problem(INVERT.replace("lut\n", "lut:foo\n", 1), env=DEBUG, inverted=True, log="creating effect lut", error="foo"),
    "mix-broken-first": problem(INVERT.replace("lut\n", "foo:lut\n", 1), env=DEBUG, inverted=True, log="creating effect lut", error="foo"),
    "mix-broken-lut": problem("effects = cas:lut\nlutFile = {dir}/missing.png\n", env=DEBUG, log="creating effect cas"),
    "lut-not-configured": problem("effects = lut\n"),
    **{f"lut-{name}": problem(f"effects = lut\nlutFile = {{dir}}/{file}\n")
       for name, file in {"png-missing": "missing.png", "png-garbage": "garbage.png", "cube-missing": "missing.cube",
                          "cube-malformed": "malformed.cube", "cube-truncated": "truncated.cube",
                          "cube-empty": "empty.cube"}.items()},
    "lut-cube-huge": problem("effects = lut\nlutFile = {dir}/huge.cube\n", memory_limit=8 << 30),
    # keyboard input
    "display-invalid": Case(INVERT, env={"DISPLAY": ":54321"}, inverted=True, problem=None),
    "display-valid": Case(INVERT, xvfb=True, inverted=True),
    "key-toggle": Case(INVERT, args=["--press", "Home"], xvfb=True, inverted=True, toggles=True),
    "key-toggle-configured": Case(INVERT + "toggleKey = F9\n", args=["--press", "F9"], xvfb=True, inverted=True, toggles=True),
    "autoactivate-off-keys": passive(args=["--press", "End"], xvfb=True),
    # overlay
    "overlay": Case(args=["--press", "End"], xvfb=True, overlay=True),
    "overlay-without-effects": Case("effects =\n", args=["--press", "End"], xvfb=True, overlay=True),
    "overlay-broken-effect": problem("effects = foo\n", args=["--press", "End"], xvfb=True, overlay=True, error="foo"),
    "overlay-invalid-key": problem(INVERT + "overlayKey = NoSuchKey\n", inverted=True, error="overlayKey"),
    # only the overlay uses fences
    "fault-overlay": problem(INVERT, args=["--press", "End"], xvfb=True, inverted=True, fault="vkCreateFence:1", error="overlay"),
    # failing vulkan calls
    "fault-vkCreateInstance": Case(fault="vkCreateInstance:1", presents=False, problem=None, exit_codes=(0, CLIENT_FAILED)),
    "fault-vkCreateDevice-persistent": Case(fault="vkCreateDevice:1+", presents=False, problem=None, exit_codes=(CLIENT_FAILED,)),
    "fault-vkCreateDevice": problem(fault="vkCreateDevice:1"),
    "fault-vkCreateSwapchainKHR": problem(fault="vkCreateSwapchainKHR:1"),
    "fault-vkCreateSwapchainKHR-recreation": problem(fault="vkCreateSwapchainKHR:2"),
    **{f"fault-{function}": problem(fault=f"{function}:1") for function in (
        "vkAllocateCommandBuffers", "vkAllocateDescriptorSets", "vkAllocateMemory", "vkBindImageMemory",
        "vkCreateCommandPool", "vkCreateDescriptorPool", "vkCreateDescriptorSetLayout", "vkCreateFramebuffer",
        "vkCreateGraphicsPipelines", "vkCreateImage", "vkCreateImageView", "vkCreatePipelineLayout",
        "vkCreateRenderPass", "vkCreateSampler", "vkCreateSemaphore", "vkCreateShaderModule")},
    "fault-vkAllocateMemory-persistent": problem(fault="vkAllocateMemory:1+"),
    "fault-lut-vkAllocateMemory": problem(INVERT, fault="vkAllocateMemory:2", recovers=True),
    "fault-lut-vkQueueSubmit": problem(INVERT, fault="vkQueueSubmit:1", recovers=True),
    # call 1 is the one of the client. The frame itself can't be rescued, so its content isn't checked.
    "fault-present-vkQueueSubmit": problem(fault="vkQueueSubmit:2", presents=False),
    # notifications
    "notify-disabled": problem(INVALID_OPTION, env={"VKBASALT_NOTIFY": "0"}, popup=False),
    "notify-without-session-bus": problem(INVALID_OPTION, env={"DBUS_SESSION_BUS_ADDRESS": None}, popup=False),
    "notify-send-missing": problem(INVALID_OPTION, notifier=None, popup=False),
    "notify-send-hanging": problem(INVALID_OPTION, notifier_hangs=True),
    "notify-gdbus": problem(INVALID_OPTION, notifier="gdbus"),
    "notify-many-problems": problem(
        "effects = cas:dls:fxaa\ncasSharpness = a\ndlsSharpness = a\ndlsDenoise = a\nfxaaQualitySubpix = a\n"
        "fxaaQualityEdgeThreshold = a\nfxaaQualityEdgeThresholdMin = a\n"),
    # valid usage of the api
    "validation-effect": Case(validation=True),
    "validation-disabled-on-launch": Case("effects = cas\nenableOnLaunch = false\n", validation=True),
    "validation-pass-through": problem("effects = foo\n", validation=True),
    "validation-features2": Case(args=["--features2"], validation=True),
}

NOTIFIER = """#!/bin/sh
{{ printf '%s\\n' "$@"; echo END; }} > '{directory}/notifications/'$$
exec {sleep} {seconds}
"""


class Run:
    """One execution of the client in a fresh directory"""

    def __init__(self, build_root, directory, case, extra_env=None):
        self.build_root, self.dir, self.case = build_root, directory, case
        self.expand = lambda text: text.replace("{dir}", directory)
        for name in ("bin", "config/vkBasalt", "data", "home", "cwd", "notifications", "implicit/vulkan/implicit_layer.d", "explicit"):
            os.makedirs(self.path(name))
        for name, content in FILES.items():
            self.write(name, content)
        if case.config is not None:
            self.write("config/vkBasalt/vkBasalt.conf", self.expand(case.config))
        if case.profile is not None:
            os.mkdir(self.path("config/vkBasalt/profiles"))
            self.write("config/vkBasalt/profiles/client.conf", self.expand(case.profile))
        self.write_layers()
        if case.notifier:
            self.write(f"bin/{case.notifier}", NOTIFIER.format(
                directory=directory, sleep=shutil.which("sleep"), seconds=NOTIFY_HANG if case.notifier_hangs else 0))
            os.chmod(self.path(f"bin/{case.notifier}"), 0o755)
        self.execute(extra_env or {})

    def path(self, name):
        return os.path.join(self.dir, name)

    def write(self, name, content):
        with open(self.path(name), "w") as file:
            file.write(content)

    def write_layers(self):
        # the shipped manifest, only the location of the library is different
        with open(os.path.join(self.build_root, "config", "vkBasalt.json")) as file:
            manifest = json.load(file)
        manifest["layer"]["library_path"] = os.path.join(self.build_root, "src", "libvkbasalt.so")
        self.write("implicit/vulkan/implicit_layer.d/vkBasalt.json", json.dumps(manifest))
        self.write("explicit/probe.json", json.dumps({"file_format_version": "1.0.0", "layer": {
            "name": "VK_LAYER_VKBASALT_TEST_probe", "type": "GLOBAL", "api_version": "1.4.0", "implementation_version": "1",
            "description": "vkBasalt test probe", "library_path": os.path.join(self.build_root, "tests", "libprobe_layer.so"),
            "functions": {"vkGetInstanceProcAddr": "probe_GetInstanceProcAddr",
                          "vkGetDeviceProcAddr": "probe_GetDeviceProcAddr"}}}))

    def environment(self, extra_env):
        layers = ["VK_LAYER_VKBASALT_TEST_probe"] + [VALIDATION_LAYER] * self.case.validation
        # Nothing but this is taken from the environment of the user. PATH is only for what vkBasalt executes.
        env = {name: os.environ[name] for name in ("LD_LIBRARY_PATH", "ASAN_OPTIONS", "UBSAN_OPTIONS") if name in os.environ}
        env.update({
            "PATH": self.path("bin"),
            "HOME": self.path("home"),
            "XDG_CONFIG_HOME": self.path("config"),
            "XDG_DATA_HOME": self.path("data"),
            "XDG_CACHE_HOME": self.path("cache"),
            "XDG_RUNTIME_DIR": self.dir,
            "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nonexistent",  # only the existence of the variable matters
            "XDG_CONFIG_DIRS": self.path("implicit"),
            "XDG_DATA_DIRS": self.path("explicit"),
            "VK_ADD_LAYER_PATH": self.path("explicit"),
            "VK_INSTANCE_LAYERS": ":".join(layers),
            "VK_DRIVER_FILES": find_driver(),
            "VK_ICD_FILENAMES": find_driver(),  # older loaders
        })
        if self.case.validation:
            env["VK_ADD_LAYER_PATH"] += ":" + os.path.dirname(find_validation_layer())
        if self.case.fault:
            env["PROBE_FAULT"] = self.case.fault
        for name, value in {**self.case.env, **extra_env}.items():
            env.pop(name, None)
            if value is not None:
                env[name] = self.expand(value)
        return env

    def execute(self, extra_env):
        def limit():
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            if self.case.memory_limit:
                resource.setrlimit(resource.RLIMIT_AS, (self.case.memory_limit,) * 2)

        env = self.environment(extra_env)
        command = [os.path.join(self.build_root, "tests", "client")] + self.case.args
        if self.case.xvfb:
            # only the client gets the isolated environment, xvfb-run would merge stderr into stdout
            script = 'exec /usr/bin/env -i DISPLAY="$DISPLAY" ${XAUTHORITY:+XAUTHORITY="$XAUTHORITY"} "$@" 2>../stderr'
            command = ["xvfb-run", "-a", "sh", "-c", script, "sh"] + [f"{k}={v}" for k, v in env.items()] + command
            env = None

        # Files instead of pipes, reading a pipe would also wait for processes started by the client.
        with open(self.path("stdout"), "w") as stdout, open(self.path("stderr"), "w") as stderr:
            process = subprocess.Popen(command, cwd=self.path("cwd"), env=env, stdin=subprocess.DEVNULL, stdout=stdout,
                                       stderr=stderr, preexec_fn=limit, start_new_session=True)
            try:
                self.exit_code = process.wait(TIMEOUT)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
                self.exit_code = None

    def output(self, name):
        with open(self.path(name), errors="replace") as file:
            return file.read()

    def frames(self, name, prefix):
        return [tuple(map(int, frame)) for frame in re.findall(prefix + r": frame (\d+) (\d+) (\d+)", self.output(name))]

    def notifications(self):
        """argv of every completed start of the fake notifier"""
        found = [self.output(os.path.join("notifications", pid)) for pid in os.listdir(self.path("notifications"))]
        return [text[:-len("\nEND\n")] for text in found if text.endswith("\nEND\n")]

    def wait_for_notifications(self, expected):
        """Returns early if a notification is expected and arrives"""
        # An unexpected one would usually be there right away, don't spend the whole time in every successful test.
        end = time.monotonic() + (NOTIFY_TIMEOUT if expected else 0.5)
        while time.monotonic() < end and not (expected and self.notifications()):
            time.sleep(0.05)
        return self.notifications()


def find_driver():
    """Always lavapipe, to be independent of the hardware"""
    for directory in ("/usr/local/share", "/usr/share", "/etc"):
        for file in sorted(glob.glob(f"{directory}/vulkan/icd.d/lvp_icd*.json")):
            return file
    skip("lavapipe is not installed")


def find_validation_layer():
    for directory in ("/usr/local/share", "/usr/share", "/etc"):
        for file in glob.glob(f"{directory}/vulkan/explicit_layer.d/*validation*.json"):
            return file
    skip("the validation layer is not installed")


def skip(reason):
    print("SKIP:", reason)
    sys.exit(SKIP)


def close(actual, expected):
    return len(actual) == len(expected) and all(abs(a - e) <= 3 for x, y in zip(actual, expected) for a, e in zip(x, y))


def validation_errors(run):
    return set(re.findall(r"\b(?:VUID|UNASSIGNED)-[\w-]+", run.output("stdout") + run.output("stderr")))


def create_infos(run):
    return re.findall("^probe: info: (.*)", run.output("stderr"), re.M)


def check(run, case):
    """Yields a description of everything that is wrong"""
    stderr = run.output("stderr")

    # the application isn't affected
    if run.exit_code is None:
        yield f"the client didn't finish within {TIMEOUT} seconds"
    elif run.exit_code not in case.exit_codes:
        yield f"the client exited with {run.exit_code}, expected {case.exit_codes}"
    if case.fault and "probe: injected" not in stderr:
        yield f"the fault {case.fault} never happened"
    if case.presents:
        rendered = run.frames("stdout", "client")
        first_inverted = 0 if case.inverted else len(rendered) // 2 if case.recovers else len(rendered)
        end = KEY_FRAME if case.toggles else len(rendered)
        expected = [tuple(255 - c for c in frame) if first_inverted <= i < end else frame for i, frame in enumerate(rendered)]
        presented = run.frames("stderr", "probe")
        if case.overlay:
            # it is hidden in the first frame of every swapchain, because the size of its window isn't known yet
            for i in range(KEY_FRAME, len(presented)):
                if i not in (KEY_FRAME, len(rendered) // 2) and close([presented[i]], [expected[i]]):
                    yield f"the overlay is missing in frame {i}"
            presented, expected = presented[:KEY_FRAME], expected[:KEY_FRAME]
        if not close(presented, expected):
            yield f"presented frames {presented}, expected {expected}"
    for invalid in re.findall("probe: invalid: (.*)", stderr):
        yield f"invalid api usage: {invalid}"

    # the user is told about problems
    errors = [text.strip() for text in re.findall("^vkBasalt err:(.*)", stderr, re.M)]
    if case.problem is True and not any(re.search(case.error, error) for error in errors):
        yield f"no error on stderr that matches '{case.error}', got {errors}"
    if case.problem is False and errors:
        yield f"unexpected errors on stderr: {errors}"
    popup = case.problem if case.popup is None else case.popup
    notifications = run.wait_for_notifications(popup)
    if popup is True and not notifications:
        yield "no notification"
    if popup is False and notifications:
        yield f"unexpected notifications: {notifications}"
    if len(notifications) > MAX_NOTIFICATIONS:
        yield f"{len(notifications)} notifications"
    if len(set(notifications)) != len(notifications):
        yield f"repeated notifications: {notifications}"
    for notification in notifications:
        if not re.search('^"?vkBasalt"?$', notification, re.M):
            yield f"notification without the title vkBasalt: {notification!r}"
        text = html.unescape(notification)
        if not any(error and error in text for error in errors) and "more problems" not in text:
            yield f"notification without the message from stderr: {notification!r}"

    if not re.search(case.log, stderr):
        yield f"nothing on stderr matches '{case.log}'"
    if case.no_log and re.search(case.no_log, stderr):
        yield f"stderr matches '{case.no_log}'"


def main():
    if sys.argv[1:] == ["--list"]:
        print("\n".join(CASES))
        return 0
    build_root, name = sys.argv[1:]
    case = CASES[name]
    if case.xvfb and not shutil.which("xvfb-run"):
        skip("xvfb-run is not installed")

    with tempfile.TemporaryDirectory(prefix="vkbasalt-test-", ignore_cleanup_errors=True) as directory:
        def execute(subdirectory, env=None):
            os.mkdir(os.path.join(directory, subdirectory))
            return Run(build_root, os.path.join(directory, subdirectory), case, env)

        run = execute("run")
        failures = list(check(run, case))

        if case.validation or case.unmodified or run.exit_code == SKIP:
            baseline = execute("baseline", DISABLE)
            if baseline.exit_code == SKIP:
                skip(baseline.output("stdout"))
            if case.unmodified and (create_infos(run) != create_infos(baseline) or not create_infos(run)):
                failures.append(f"create infos {create_infos(run)}, without vkBasalt {create_infos(baseline)}")
            if case.validation:
                failures += [f"validation error only with vkBasalt: {error}"
                             for error in sorted(validation_errors(run) - validation_errors(baseline))]

        for stream in ("stdout", "stderr"):
            print(f"--- {stream} ---\n{run.output(stream)}")
        for failure in failures:
            print("FAIL:", failure)
        return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
