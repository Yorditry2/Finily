cmake_minimum_required(VERSION 3.20)
project(finily_microtex VERSION 1.0.0 LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS Core Gui)

# Disable host filesystem font auto-discovery; Finily embeds math fonts via Qt resources.
set(HAVE_AUTO_FONT_FIND OFF)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/microtexconfig.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/microtexconfig.h"
    @ONLY
)

set(FINILY_MICROTEX_SOURCES
    # atom
    lib/atom/atom.cpp
    lib/atom/atom_accent.cpp
    lib/atom/atom_basic.cpp
    lib/atom/atom_box.cpp
    lib/atom/atom_char.cpp
    lib/atom/atom_delim.cpp
    lib/atom/atom_fence.cpp
    lib/atom/atom_font.cpp
    lib/atom/atom_frac.cpp
    lib/atom/atom_matrix.cpp
    lib/atom/atom_misc.cpp
    lib/atom/atom_operator.cpp
    lib/atom/atom_root.cpp
    lib/atom/atom_row.cpp
    lib/atom/atom_scripts.cpp
    lib/atom/atom_sideset.cpp
    lib/atom/atom_space.cpp
    lib/atom/atom_stack.cpp
    lib/atom/atom_text.cpp
    lib/atom/atom_vrow.cpp
    lib/atom/atom_zstack.cpp
    lib/atom/colors_def.cpp
    # box
    lib/box/box.cpp
    lib/box/box_factory.cpp
    lib/box/box_group.cpp
    lib/box/box_single.cpp
    # core
    lib/core/debug_config.cpp
    lib/core/formula.cpp
    lib/core/formula_def.cpp
    lib/core/glue.cpp
    lib/core/localized_num.cpp
    lib/core/parser.cpp
    lib/core/split.cpp
    # env
    lib/env/env.cpp
    lib/env/units.cpp
    # graphic
    lib/graphic/font_style.cpp
    lib/graphic/graphic.cpp
    lib/graphic/graphic_basic.cpp
    # macro
    lib/macro/macro.cpp
    lib/macro/macro_accent.cpp
    lib/macro/macro_colors.cpp
    lib/macro/macro_def.cpp
    lib/macro/macro_delims.cpp
    lib/macro/macro_fonts.cpp
    lib/macro/macro_frac.cpp
    lib/macro/macro_misc.cpp
    lib/macro/macro_scripts.cpp
    lib/macro/macro_space.cpp
    lib/macro/macro_styles.cpp
    # otf
    lib/otf/clm.cpp
    lib/otf/fontsense.cpp
    lib/otf/glyph.cpp
    lib/otf/otf.cpp
    lib/otf/path.cpp
    # render
    lib/render/builder.cpp
    lib/render/render.cpp
    # unimath
    lib/unimath/font_src.cpp
    lib/unimath/math_type.cpp
    lib/unimath/uni_char.cpp
    lib/unimath/uni_font.cpp
    lib/unimath/uni_symbol.cpp
    # utils
    lib/utils/string_utils.cpp
    lib/utils/utf.cpp
    lib/utils/utils.cpp
    # entry
    lib/microtex.cpp
    # Qt6 backend (Qt6::Core + Qt6::Gui only, no Qt6::Widgets)
    platform/qt/graphic_qt.h
    platform/qt/graphic_qt.cpp
    # embedded font resources (.clm2 + .otf)
    microtex_res.qrc
)

add_library(finily_microtex STATIC ${FINILY_MICROTEX_SOURCES})

set_target_properties(finily_microtex PROPERTIES
    AUTORCC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(finily_microtex SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/platform/qt"
    "${CMAKE_CURRENT_BINARY_DIR}"
)

target_compile_definitions(finily_microtex
    PUBLIC
        MICROTEX_STATIC
    PRIVATE
        GLYPH_RENDER_TYPE=0
)

if(MSVC)
    target_compile_options(finily_microtex PRIVATE /utf-8 /EHsc)
else()
    target_compile_options(finily_microtex PRIVATE -fexceptions)
endif()

target_link_libraries(finily_microtex PUBLIC Qt6::Core Qt6::Gui)
