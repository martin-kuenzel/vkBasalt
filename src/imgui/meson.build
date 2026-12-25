imgui_src = [
    'imgui.cpp',
    'imgui_draw.cpp',
    'imgui_tables.cpp',
    'imgui_widgets.cpp',
]

# hidden symbols, because the game might use another version of Dear ImGui
imgui_lib = static_library('imgui', imgui_src,
    override_options : ['unity=off'],
    gnu_symbol_visibility : 'hidden')

imgui_dep = declare_dependency(
    include_directories : include_directories('.'),
    link_with : [ imgui_lib ])
