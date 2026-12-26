cmake_minimum_required(VERSION 3.20)
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()
cmake_path(CONVERT "${UCRT}" TO_CMAKE_PATH_LIST UCRT NORMALIZE)

# The MSYS2 Qt DLLs use shared libraries from the UCRT64 toolchain.
# windeployqt selects Qt plugins, then CMake follows each PE import.
file(GLOB_RECURSE plugins "${STAGE}/*.dll")
set(CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM "windows+pe")
set(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL objdump)
set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND "${OBJDUMP}")

file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${STAGE}/finily.exe"
    LIBRARIES ${plugins}
    DIRECTORIES "${UCRT}/bin"
    PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
    POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]"
    CONFLICTING_DEPENDENCIES_PREFIX conflicts
    RESOLVED_DEPENDENCIES_VAR dependencies
    UNRESOLVED_DEPENDENCIES_VAR unresolved
)
if(unresolved)
    message(FATAL_ERROR "Missing runtime DLLs: ${unresolved}")
endif()

# Plugins may resolve a Qt DLL from UCRT64 that windeployqt already staged.
foreach(name IN LISTS conflicts_FILENAMES)
    if(NOT EXISTS "${STAGE}/${name}")
        message(FATAL_ERROR "Conflicting runtime DLLs for ${name}: ${conflicts_${name}}")
    endif()
endforeach()

foreach(dependency IN LISTS dependencies)
    cmake_path(IS_PREFIX UCRT "${dependency}" NORMALIZE in_toolchain)
    if(in_toolchain)
        file(COPY "${dependency}" DESTINATION "${STAGE}")
    endif()
endforeach()

# Bundle official Microsoft ONNX Runtime (win-x64) so Finily never falls back to
# Windows' stub System32/onnxruntime.dll (which does not export OrtGetApiBase).
if(NOT DEFINED ORT_DIR OR NOT EXISTS "${ORT_DIR}/onnxruntime.dll")
    message(FATAL_ERROR "Missing ORT_DIR/onnxruntime.dll (got ORT_DIR='${ORT_DIR}')")
endif()
file(COPY "${ORT_DIR}/onnxruntime.dll" DESTINATION "${STAGE}")
if(EXISTS "${ORT_DIR}/onnxruntime_providers_shared.dll")
    file(COPY "${ORT_DIR}/onnxruntime_providers_shared.dll" DESTINATION "${STAGE}")
endif()
if(EXISTS "${ORT_DIR}/LICENSE")
    configure_file("${ORT_DIR}/LICENSE" "${STAGE}/Licencias/ONNXRuntime-LICENSE.txt" COPYONLY)
endif()

# Stage MSVC CRT redistributable DLLs required by official onnxruntime.dll so
# OCR works even on fresh Windows installs without VC++ Redistributable.
file(GLOB vs_crt_dirs
    "C:/Program Files/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT"
    "C:/Program Files (x86)/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT"
)
if(vs_crt_dirs)
    list(SORT vs_crt_dirs)
    list(GET vs_crt_dirs -1 vs_crt_dir)
    foreach(crt_dll IN ITEMS vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_1.dll)
        if(EXISTS "${vs_crt_dir}/${crt_dll}")
            file(COPY "${vs_crt_dir}/${crt_dll}" DESTINATION "${STAGE}")
        endif()
    endforeach()
endif()

file(COPY "${UCRT}/share/licenses/" DESTINATION "${STAGE}/Licencias")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/Componentes.txt" DESTINATION "${STAGE}/Licencias")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../LICENSE" DESTINATION "${STAGE}/Licencias")
configure_file("${CMAKE_CURRENT_LIST_DIR}/../third_party/MicroTeX/LICENSE"
               "${STAGE}/Licencias/MicroTeX-LICENSE.txt" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/../third_party/MicroTeX/res/lm-math/README"
               "${STAGE}/Licencias/LatinModernMath-LICENSE.txt" COPYONLY)
file(GLOB font_licenses "${CMAKE_CURRENT_LIST_DIR}/../resources/fonts/*-OFL.txt")
if(NOT font_licenses)
    message(FATAL_ERROR "Missing font license files (*-OFL.txt) in resources/fonts")
endif()
file(COPY ${font_licenses} DESTINATION "${STAGE}/Licencias")

set(required_stage_files
    "${STAGE}/finily.exe"
    "${STAGE}/Qt6Core.dll"
    "${STAGE}/Qt6Gui.dll"
    "${STAGE}/Qt6Network.dll"
    "${STAGE}/Qt6OpenGL.dll"
    "${STAGE}/Qt6OpenGLWidgets.dll"
    "${STAGE}/Qt6Pdf.dll"
    "${STAGE}/Qt6Svg.dll"
    "${STAGE}/Qt6Widgets.dll"
    "${STAGE}/onnxruntime.dll"
    "${STAGE}/platforms/qwindows.dll"
    "${STAGE}/iconengines/qsvgicon.dll"
    "${STAGE}/imageformats/qsvg.dll"
    "${STAGE}/tls/qschannelbackend.dll"
    "${STAGE}/Licencias/LICENSE"
    "${STAGE}/Licencias/Componentes.txt"
    "${STAGE}/Licencias/MicroTeX-LICENSE.txt"
    "${STAGE}/Licencias/LatinModernMath-LICENSE.txt"
    "${STAGE}/Licencias/ONNXRuntime-LICENSE.txt"
)
foreach(font_license IN LISTS font_licenses)
    get_filename_component(font_license_name "${font_license}" NAME)
    list(APPEND required_stage_files "${STAGE}/Licencias/${font_license_name}")
endforeach()
foreach(required_file IN LISTS required_stage_files)
    if(NOT EXISTS "${required_file}")
        message(FATAL_ERROR "Missing staged Windows runtime file: ${required_file}")
    endif()
endforeach()

# The temporary welcome process uses Qt Widgets and Svg. Stage only the DLLs
# it and the Windows platform plugin import, independently of the payload.
if(DEFINED WELCOME_STAGE)
    file(MAKE_DIRECTORY "${WELCOME_STAGE}/platforms")
    file(COPY "${WELCOME_EXE}" DESTINATION "${WELCOME_STAGE}")
    file(COPY "${STAGE}/platforms/qwindows.dll" DESTINATION "${WELCOME_STAGE}/platforms")
    file(GET_RUNTIME_DEPENDENCIES
        EXECUTABLES "${WELCOME_STAGE}/finily-setup-ui.exe"
        LIBRARIES "${WELCOME_STAGE}/platforms/qwindows.dll"
        DIRECTORIES "${STAGE}" "${UCRT}/bin"
        PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
        POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]"
        RESOLVED_DEPENDENCIES_VAR welcome_dependencies
        UNRESOLVED_DEPENDENCIES_VAR welcome_unresolved
    )
    if(welcome_unresolved)
        message(FATAL_ERROR "Missing welcome UI runtime DLLs: ${welcome_unresolved}")
    endif()
    file(COPY ${welcome_dependencies} DESTINATION "${WELCOME_STAGE}")
endif()
