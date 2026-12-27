subdir('shader')
subdir('reshade')
subdir('imgui')

vkBasalt_src = [
    'basalt.cpp',
    'buffer.cpp',
    'command_buffer.cpp',
    'config.cpp',
    'config_file.cpp',
    'descriptor_set.cpp',
    'effect_cas.cpp',
    'effect_catalog.cpp',
    'effect.cpp',
    'effect_deband.cpp',
    'effect_dls.cpp',
    'effect_fxaa.cpp',
    'effect_lut.cpp',
    'effect_reshade.cpp',
    'effect_settings.cpp',
    'effect_simple.cpp',
    'effect_smaa.cpp',
    'effect_state.cpp',
    'effect_transfer.cpp',
    'executable_name.cpp',
    'fake_swapchain.cpp',
    'format.cpp',
    'framebuffer.cpp',
    'graphics_pipeline.cpp',
    'image.cpp',
    'image_view.cpp',
    'keyboard_input.cpp',
    'logger.cpp',
    'logical_swapchain.cpp',
    'lut_cube.cpp',
    'memory.cpp',
    'notifier.cpp',
    'overlay.cpp',
    'overlay_renderer.cpp',
    'renderpass.cpp',
    'reshade_uniforms.cpp',
    'sampler.cpp',
    'shader.cpp',
    'stb_image.c',
    'stb_image_resize.c',
    'util.cpp',
    'vkdispatch.cpp',
]

x11_dep = dependency('x11')
xcb_dep = dependency('xcb')
threads_dep = dependency('threads')

conf_paths = configuration_data()
conf_paths.set_quoted('SYSCONFDIR', join_paths(get_option('prefix'), get_option('sysconfdir')))
conf_paths.set_quoted('DATADIR', join_paths(get_option('prefix'), get_option('datadir')))

configure_file(output: 'config_paths.hpp',
               configuration : conf_paths)

# X11/X.h library contains many definitions (e.g. None)
# which conflicts with the rest codebase with with Meson --unity=on option
keyboard_input_x11_lib = static_library('keyboard_input_x11', 'keyboard_input_x11.cpp', 'overlay_input_x11.cpp', 'input_grab.cpp',
    dependencies : [x11_dep, xcb_dep, threads_dep],
    gnu_symbol_visibility: 'hidden')

vkBasalt_lib = shared_library(meson.project_name().to_lower(), 
    vkBasalt_src, shader_include,
    link_with: [keyboard_input_x11_lib],
    include_directories : vkBasalt_include_path,
    dependencies : [x11_dep, xcb_dep, threads_dep, reshade_dep, imgui_dep],
    gnu_symbol_visibility: 'hidden',
    install : true,
    install_dir : lib_dir)

if get_option('with_tools')
    # Compiled again instead of sharing the objects, so that the library stays independent of the tool
    shader_check_src = [
        'shader_check.cpp',
        'buffer.cpp',
        'command_buffer.cpp',
        'config.cpp',
        'config_file.cpp',
        'descriptor_set.cpp',
        'effect_reshade.cpp',
        'effect_settings.cpp',
        'executable_name.cpp',
        'fake_swapchain.cpp',
        'format.cpp',
        'framebuffer.cpp',
        'graphics_pipeline.cpp',
        'image.cpp',
        'image_view.cpp',
        'logger.cpp',
        'memory.cpp',
        'notifier.cpp',
        'renderpass.cpp',
        'reshade_uniforms.cpp',
        'sampler.cpp',
        'stb_image.c',
        'stb_image_resize.c',
        'vkdispatch.cpp',
    ]

    # the Vulkan loader is opened at runtime, dlopen is part of libc since glibc 2.34
    shader_check = executable('vkbasalt-shader-check', shader_check_src,
        cpp_args : ['-DVKBASALT_VERSION="' + meson.project_version() + '"'],
        dependencies : [reshade_dep, cpp.find_library('dl', required : false)],
        gnu_symbol_visibility : 'hidden',
        install : true)
endif
