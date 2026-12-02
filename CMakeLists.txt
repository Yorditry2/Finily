cmake_minimum_required(VERSION 3.20)
project(finily VERSION 0.4.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

option(FINILY_BUILD_TESTS "Build automated unit tests" ON)
option(FINILY_DEV_SNAPSHOTS "Enable developer FINILY_SNAPSHOT* capture hooks" OFF)
option(FINILY_FLATPAK "Install reverse-DNS desktop metadata for Flatpak" OFF)

if(FINILY_FLATPAK)
    set(FINILY_DESKTOP_ID "io.github.yorditry2.Finily")
else()
    set(FINILY_DESKTOP_ID "finily")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Widgets Pdf Svg)

add_subdirectory(third_party/MicroTeX)

add_library(finily_engine STATIC
    src/core/Types.h
    src/core/Utils.h
    src/core/ShapeProtocols.h
    src/core/FontCatalog.h
    src/core/FontCatalog.cpp
    src/engine/DocumentSerializer.h
    src/engine/DocumentSerializer.cpp
    src/engine/LibraryStore.h
    src/engine/LibraryStore.cpp
    src/engine/LibraryFolders.cpp
    src/engine/LibraryTrash.cpp
    src/engine/LibraryMetadata.cpp
    src/engine/NotebookDocument.h
    src/engine/NotebookDocument.cpp
    src/engine/InkEngine.h
    src/engine/InkEngine.cpp
    src/engine/LiveStroke.h
    src/engine/LiveStroke.cpp
    src/engine/GeometryEngine.h
    src/engine/GeometryInternal.h
    src/engine/GeometryEngine.cpp
    src/engine/GeometryEditing.cpp
    src/engine/SmartGuides.h
    src/engine/SmartGuides.cpp
    src/engine/RegionGeometry.h
    src/engine/RegionGeometry.cpp
    src/engine/LassoEngine.h
    src/engine/LassoEngine.cpp
    src/engine/PdfEngine.h
    src/engine/PdfEngine.cpp
    src/engine/PdfImport.h
    src/engine/PdfImport.cpp
    src/engine/PdfPageCache.h
    src/engine/PdfPageCache.cpp
    src/engine/StickerLibrary.h
    src/engine/StickerCatalogInternal.h
    src/engine/StickerCatalogGeometry.cpp
    src/engine/StickerCatalogScience.cpp
    src/engine/StickerLibrary.cpp
    src/engine/UpdateManager.h
    src/engine/UpdateManager.cpp
    src/engine/ImageVectorizer.h
    src/engine/ImageVectorizer.cpp
    src/engine/TextEngine.h
    src/engine/TextEngine.cpp
    src/engine/SlideTemplates.h
    src/engine/SlideTemplates.cpp
    src/engine/SlideBlocks.h
    src/engine/SlideBlocks.cpp
    src/engine/OnnxRuntimeLoader.h
    src/engine/OnnxRuntimeLoader.cpp
    src/engine/OcrModelDownloader.h
    src/engine/OcrModelDownloader.cpp
    src/engine/MathRenderEngine.h
    src/engine/MathRenderEngine.cpp
    src/engine/MathOcrEngine.h
    src/engine/MathOcrEngine.cpp
    src/engine/HandwritingOcrEngine.h
    src/engine/HandwritingOcrEngine.cpp
    src/engine/SpellChecker.h
    src/engine/SpellChecker.cpp
    src/engine/MathEvaluator.h
    src/engine/MathEvaluator.cpp
    src/engine/SmartCalc.h
    src/engine/SmartCalc.cpp
)

target_include_directories(finily_engine PUBLIC src)
target_link_libraries(finily_engine PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::Pdf Qt6::Svg)
target_link_libraries(finily_engine PRIVATE finily_microtex)

set(FINILY_APP_SOURCES
    src/main.cpp
    src/ui/CanvasWidget.h
    src/ui/CanvasWidgetInternal.h
    src/ui/CanvasWidget.cpp
    src/ui/CanvasDocument.cpp
    src/ui/CanvasInput.cpp
    src/ui/CanvasRender.cpp
    src/ui/CanvasSelection.cpp
    src/ui/GpuCanvasSurface.h
    src/ui/GpuCanvasSurface.cpp
    src/ui/FloatingToolbar.h
    src/ui/FloatingToolbar.cpp
    src/ui/ToolbarPopovers.cpp
    src/ui/DesignTokens.h
    src/ui/editor/EditorTheme.h
    src/ui/editor/EditorTheme.cpp
    src/ui/editor/EditorColorPopover.h
    src/ui/editor/EditorColorPopover.cpp
    src/ui/editor/EditorChrome.h
    src/ui/editor/EditorChrome.cpp
    src/ui/editor/EditorToolPanels.h
    src/ui/editor/EditorToolPanels.cpp
    src/ui/editor/EditorSidePanels.h
    src/ui/editor/EditorSidePanels.cpp
    src/ui/editor/EditorContextCapsules.h
    src/ui/editor/EditorContextCapsules.cpp
    src/ui/editor/EditorModals.h
    src/ui/editor/EditorModals.cpp
    src/ui/UiIcons.h
    src/ui/UiIcons.cpp
    src/ui/home/HomeTheme.h
    src/ui/home/HomeTheme.cpp
    src/ui/home/HomeMotion.h
    src/ui/home/HomeMotion.cpp
    src/ui/home/HomeIcons.cpp
    src/ui/home/HomeSidebar.h
    src/ui/home/HomeSidebar.cpp
    src/ui/home/HomeHeader.h
    src/ui/home/HomeHeader.cpp
    src/ui/home/LibraryObjects.h
    src/ui/home/LibraryObjects.cpp
    src/ui/home/ObjectCard.h
    src/ui/home/ObjectCard.cpp
    src/ui/home/LibraryViews.h
    src/ui/home/LibraryViews.cpp
    src/ui/home/SettingsView.h
    src/ui/home/SettingsView.cpp
    src/ui/home/PressureCalibration.h
    src/ui/home/PressureCalibration.cpp
    src/ui/home/FolderCards.h
    src/ui/home/FolderCards.cpp
    src/ui/home/NotebookCards.h
    src/ui/home/NotebookCards.cpp
    src/ui/home/CreateMenu.h
    src/ui/home/CreateMenu.cpp
    src/ui/home/HomeMenu.h
    src/ui/home/HomeMenu.cpp
    src/ui/home/TrashCards.h
    src/ui/home/TrashCards.cpp
    src/ui/home/SheetWidgets.h
    src/ui/home/SheetWidgets.cpp
    src/ui/home/GlassSheet.h
    src/ui/home/GlassSheet.cpp
    src/ui/home/NewFolderSheet.h
    src/ui/home/NewFolderSheet.cpp
    src/ui/home/BoardColorPopover.h
    src/ui/home/BoardColorPopover.cpp
    src/ui/home/NewBoardSheet.h
    src/ui/home/NewBoardSheet.cpp
    src/ui/home/NewNotebookSheet.h
    src/ui/home/NewNotebookSheet.cpp
    src/ui/home/NewPresentationSheet.h
    src/ui/home/NewPresentationSheet.cpp
    src/ui/home/MoveToSheet.h
    src/ui/home/MoveToSheet.cpp
    src/ui/home/UpdateBanner.h
    src/ui/home/UpdateBanner.cpp
    src/ui/HomeScreen.h
    src/ui/HomeScreen.cpp
    src/ui/HomeScreenActions.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

add_executable(finily ${FINILY_APP_SOURCES})
target_link_libraries(finily PRIVATE finily_engine Qt6::Widgets)
# Lienzo GPU opcional (FINILY_GPU_CANVAS=1).
find_package(Qt6 REQUIRED COMPONENTS OpenGL OpenGLWidgets)
target_link_libraries(finily PRIVATE Qt6::OpenGL Qt6::OpenGLWidgets)
target_compile_definitions(finily PRIVATE FINILY_HAS_GPU_CANVAS=1)
target_compile_definitions(finily PRIVATE
    FINILY_VERSION="${PROJECT_VERSION}"
    FINILY_DESKTOP_ID="${FINILY_DESKTOP_ID}"
)

# Las fuentes viven en finily_engine para que tanto la app como las suites de
# ctest (QT_QPA_PLATFORM=offscreen) encuentren :/resources/fonts/*.ttf.
qt_add_resources(finily_engine "finily_fonts"
    PREFIX "/"
    FILES
        resources/fonts/InterVariable.ttf
        resources/fonts/Caveat.ttf
        resources/fonts/JetBrainsMono.ttf
        resources/fonts/Montserrat.ttf
        resources/fonts/BebasNeue.ttf
        resources/fonts/LeagueSpartan.ttf
        resources/fonts/PlayfairDisplay.ttf
        resources/fonts/PlusJakartaSans.ttf
        resources/fonts/Kalam.ttf
        resources/fonts/STIXTwoText.ttf
)
qt_add_resources(finily_engine "finily_dict"
    PREFIX "/"
    FILES
        resources/dict/es_freq.txt
)
file(GLOB FINILY_ICON_FILES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/*/*.svg")
qt_add_resources(finily "finily_icons"
    PREFIX "/"
    FILES ${FINILY_ICON_FILES}
)

if(FINILY_DEV_SNAPSHOTS)
    target_compile_definitions(finily PRIVATE FINILY_DEV_SNAPSHOTS=1)
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/finily-version.txt" "${PROJECT_VERSION}\n")

if(WIN32)
    target_sources(finily PRIVATE windows/finily.rc)
    set_target_properties(finily PROPERTIES WIN32_EXECUTABLE TRUE)
    install(TARGETS finily RUNTIME DESTINATION .)
elseif(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS finily RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    if(FINILY_FLATPAK)
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/linux/finily.desktop" _finily_desktop_content)
        string(REPLACE "Icon=finily" "Icon=${FINILY_DESKTOP_ID}" _finily_desktop_content "${_finily_desktop_content}")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${FINILY_DESKTOP_ID}.desktop" "${_finily_desktop_content}")
        install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${FINILY_DESKTOP_ID}.desktop"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
        install(FILES linux/finily-mime.xml
            DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages
            RENAME ${FINILY_DESKTOP_ID}.xml)
        install(FILES resources/icons/app/finily-app.svg
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
            RENAME ${FINILY_DESKTOP_ID}.svg)
        install(FILES linux/io.github.yorditry2.Finily.metainfo.xml
            DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    else()
        install(FILES linux/finily.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
        install(FILES linux/finily-mime.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages RENAME finily.xml)
        install(FILES resources/icons/app/finily-app.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME finily.svg)
    endif()
    file(GLOB FINILY_FONT_LICENSES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
         "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/*-OFL.txt")
    install(FILES LICENSE ${FINILY_FONT_LICENSES} DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily)
    install(FILES third_party/MicroTeX/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily RENAME MicroTeX-LICENSE.txt)
    install(FILES third_party/MicroTeX/res/lm-math/README DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily RENAME LatinModernMath-LICENSE.txt)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(finily_engine PRIVATE -Wall -Wextra)
    target_compile_options(finily PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(finily_engine PRIVATE /utf-8)
    target_compile_options(finily PRIVATE /utf-8)
endif()

if(FINILY_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    macro(finily_add_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE finily_engine Qt6::Test)
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(${name} PRIVATE -Wall -Wextra)
        elseif(MSVC)
            target_compile_options(${name} PRIVATE /utf-8)
        endif()
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endmacro()
    finily_add_test(test_ink_and_live tests/test_ink_and_live.cpp)
    finily_add_test(test_ink_replay tests/test_ink_replay.cpp)
    finily_add_test(test_geometry_and_regions tests/test_geometry_and_regions.cpp)
    finily_add_test(test_smart_guides tests/test_smart_guides.cpp)
    finily_add_test(test_lasso tests/test_lasso.cpp)
    finily_add_test(test_document_and_pdf tests/test_document_and_pdf.cpp)
    finily_add_test(test_text_and_slides tests/test_text_and_slides.cpp)
    finily_add_test(test_math_render tests/test_math_render.cpp)
    finily_add_test(test_math_ocr tests/test_math_ocr.cpp)
    finily_add_test(test_handwriting_ocr tests/test_handwriting_ocr.cpp)
    finily_add_test(test_spell_checker tests/test_spell_checker.cpp)
    finily_add_test(test_math_eval tests/test_math_eval.cpp)
    finily_add_test(test_smart_calc tests/test_smart_calc.cpp)
    finily_add_test(test_library_store tests/test_library_store.cpp)
    finily_add_test(test_updates tests/test_updates.cpp)
    finily_add_test(test_gpu_canvas tests/test_gpu_canvas.cpp)
    target_sources(test_gpu_canvas PRIVATE src/ui/GpuCanvasSurface.cpp)
    target_link_libraries(test_gpu_canvas PRIVATE Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets)
    target_compile_definitions(test_gpu_canvas PRIVATE FINILY_HAS_GPU_CANVAS=1)
    set_target_properties(test_gpu_canvas PROPERTIES AUTOMOC ON)
endif()
