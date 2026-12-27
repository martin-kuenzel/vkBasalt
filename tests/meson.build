test('effect_state', executable('effect_state_test', 'effect_state_test.cpp', '../src/effect_state.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('effect_catalog', executable('effect_catalog_test', 'effect_catalog_test.cpp', '../src/effect_catalog.cpp', '../src/effect_settings.cpp', '../src/effect_state.cpp', '../src/config.cpp', '../src/config_file.cpp', '../src/executable_name.cpp', '../src/logger.cpp', '../src/notifier.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('effect_settings', executable('effect_settings_test', 'effect_settings_test.cpp', '../src/effect_settings.cpp', '../src/config.cpp', '../src/config_file.cpp', '../src/executable_name.cpp', '../src/logger.cpp', '../src/notifier.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('config_file', executable('config_file_test', 'config_file_test.cpp', '../src/config_file.cpp', '../src/executable_name.cpp', '../src/config.cpp', '../src/logger.cpp', '../src/notifier.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('executable_name', executable('executable_name_test', 'executable_name_test.cpp', '../src/executable_name.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('lut_cube', executable('lut_cube_test', 'lut_cube_test.cpp', '../src/lut_cube.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('input_grab', executable('input_grab_test', 'input_grab_test.cpp', '../src/input_grab.cpp',
    include_directories : include_directories('../src'),
    build_by_default : false))

test('shader_compiler', executable('shader_compiler_test', 'shader_compiler_test.cpp',
    include_directories : include_directories('../src'),
    dependencies : reshade_dep,
    build_by_default : false))

if get_option('with_tools')
    test('shader_check', import('python').find_installation('python3'),
        args : [files('shader_check_test.py'), shader_check, meson.current_source_dir() / 'shaders'],
        timeout : 120)
endif

if get_option('with_integration_tests')
    if not get_option('with_json')
        error('with_integration_tests needs with_json')
    endif

    vulkan_dep = dependency('vulkan')

    client = executable('client', 'client.c',
        dependencies : [vulkan_dep, cpp.find_library('dl', required : false)])
    probe_layer = shared_module('probe_layer', 'probe_layer.c',
        dependencies : vulkan_dep.partial_dependency(compile_args : true, includes : true),
        gnu_symbol_visibility : 'hidden')

    python = import('python').find_installation('python3')
    foreach name : run_command(python, files('run.py'), '--list', check : true).stdout().split()
        test(name, python,
            suite : 'integration',
            args : [files('run.py'), meson.project_build_root(), name],
            timeout : 60,
            depends : [vkBasalt_lib, client, probe_layer])
    endforeach
endif
