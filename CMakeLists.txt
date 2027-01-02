cmake_minimum_required(VERSION 3.20)
project(finily VERSION 0.7.0 LANGUAGES CXX)
# «prueba4» da 0.6.3-prueba4: quien la tenga recibirá el aviso cuando salga la 0.6.3.
set(FINILY_PRERELEASE "" CACHE STRING "Nombre de la versión de prueba; vacío en las publicadas")
set(FINILY_FULL_VERSION "${PROJECT_VERSION}")
if(FINILY_PRERELEASE)
    string(APPEND FINILY_FULL_VERSION "-${FINILY_PRERELEASE}")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Release, RelWithDebInfo, Debug)" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(ANDROID)
    set(FINILY_TESTS_DEFAULT OFF)
else()
    set(FINILY_TESTS_DEFAULT ON)
endif()
option(FINILY_BUILD_TESTS "Build automated unit tests" ${FINILY_TESTS_DEFAULT})
option(FINILY_DEV_SNAPSHOTS "Enable developer FINILY_SNAPSHOT* capture hooks" OFF)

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
    src/engine/InkInternal.h
    src/engine/InkEngine.cpp
    src/engine/LiveInkRenderer.cpp
    src/engine/PageTemplates.cpp
    src/engine/PageTemplates.h
    src/engine/UserTemplates.cpp
    src/engine/UserTemplates.h
    src/engine/LiveStroke.h
    src/engine/LiveStroke.cpp
    src/engine/GeometryEngine.h
    src/engine/GeometryInternal.h
    src/engine/GeometryEngine.cpp
    src/engine/GeometryLinks.cpp
    src/engine/GeometryEditing.cpp
    src/engine/FigureRules.cpp
    src/engine/GeometrySnap.cpp
    src/engine/ShapeRecognition.cpp
    src/engine/SmartGuides.h
    src/engine/SmartGuides.cpp
    src/engine/RegionGeometry.h
    src/engine/RegionGeometry.cpp
    src/engine/LassoEngine.h
    src/engine/LassoEngine.cpp
    src/engine/HandwritingRefiner.h
    src/engine/HandwritingRefiner.cpp
    src/engine/PdfEngine.h
    src/engine/PdfEngine.cpp
    src/engine/PdfImport.h
    src/engine/PdfImport.cpp
    src/engine/PdfKeeper.h
    src/engine/PdfKeeper.cpp
    src/engine/PdfPageCache.h
    src/engine/PdfPageCache.cpp
    src/engine/StickerLibrary.h
    src/engine/StickerLibrary.cpp
    src/engine/StoreCatalog.h
    src/engine/StoreCatalog.cpp
    src/engine/PageLayers.h
    src/engine/PageLayers.cpp
    src/engine/Watermark.h
    src/engine/Watermark.cpp
    src/engine/ElementsLibrary.h
    src/engine/ElementsLibrary.cpp
    src/engine/UpdateManager.h
    src/engine/UpdateManager.cpp
    src/engine/TextEngine.h
    src/engine/TextEngine.cpp
    src/engine/PageBackdrop.h
    src/engine/PageBackdrop.cpp
    src/engine/MathRenderEngine.h
    src/engine/MathRenderEngine.cpp
    src/engine/OnnxRuntimeLoader.h
    src/engine/OnnxRuntimeLoader.cpp
    src/engine/OcrModelDownloader.h
    src/engine/OcrModelDownloader.cpp
    src/engine/CachedFormulaDecoder.h
    src/engine/CachedFormulaDecoder.cpp
    src/engine/MathOcrEngine.h
    src/engine/MathOcrInternal.h
    src/engine/MathOcrEngine.cpp
    src/engine/MathOcrGeometry.cpp
    src/engine/MathOcrPostProcess.cpp
    src/engine/TextOcrEngine.h
    src/engine/TextOcrInternal.h
    src/engine/TextOcrEngine.cpp
    src/engine/TextOcrLayout.cpp
    src/engine/SpanishLineFusion.h
    src/engine/SpanishLineFusion.cpp
    src/engine/SpanishTextCorrector.h
    src/engine/SpanishTextCorrector.cpp
    src/engine/MathEvaluator.h
    src/engine/MathEvaluator.cpp
    src/engine/SmartCalc.h
    src/engine/SmartCalc.cpp
    src/engine/AudioNotesStore.h
    src/engine/AudioNotesStore.cpp
    src/platform/AudioSession.h
    src/platform/AudioSession.cpp
    third_party/Clipper2/src/clipper.engine.cpp
    third_party/Clipper2/src/clipper.offset.cpp
)

if(ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
    target_sources(finily_engine PRIVATE src/platform/AndroidPlatform.h src/platform/AndroidPlatform.cpp)
    target_link_libraries(finily_engine PRIVATE Qt6::GuiPrivate)
endif()
target_include_directories(finily_engine PUBLIC src)
target_include_directories(finily_engine SYSTEM PRIVATE third_party/Clipper2/include)
target_link_libraries(finily_engine PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::Pdf Qt6::Svg)
target_link_libraries(finily_engine PRIVATE finily_microtex)

add_library(finily_welcome STATIC
    src/ui/welcome/WelcomeArt.cpp
    src/ui/welcome/WelcomeButton.cpp
    src/ui/welcome/WelcomeDrawing.cpp
    src/ui/welcome/WelcomeScenes.cpp
    src/ui/welcome/WelcomeWidget.cpp
)
target_link_libraries(finily_welcome PUBLIC Qt6::Widgets)
target_include_directories(finily_welcome PUBLIC src)
qt_add_resources(finily_welcome "finily_welcome_art"
    PREFIX "/bienvenida"
    BASE "branding/bienvenida"
    FILES
        branding/bienvenida/a/app-o.png
        branding/bienvenida/a/app.png
        branding/bienvenida/a/azul.png
        branding/bienvenida/a/boli.png
        branding/bienvenida/a/cuad0.png
        branding/bienvenida/a/cuad1.png
        branding/bienvenida/a/cuad2.png
        branding/bienvenida/a/cuad3.png
        branding/bienvenida/a/cuad4.png
        branding/bienvenida/a/elem2.png
        branding/bienvenida/a/pluma.png
        branding/bienvenida/a/resal.png
)

set(FINILY_APP_SOURCES
    src/ui/welcome/WelcomeStartup.cpp
    src/main.cpp
    src/ui/CanvasWidget.h
    src/ui/CanvasWidgetInternal.h
    src/ui/CanvasWidget.cpp
    src/ui/CanvasEvents.cpp
    src/ui/CanvasLayers.cpp
    src/ui/CanvasToolBanks.cpp
    src/ui/PointerLibrary.cpp
    src/ui/CanvasCrop.cpp
    src/ui/CanvasDocument.cpp
    src/ui/CanvasInputInternal.h
    src/ui/CanvasInput.cpp
    src/ui/CanvasInputErase.cpp
    src/ui/CanvasInputInk.cpp
    src/ui/CanvasInputLasso.cpp
    src/ui/CanvasInputSelect.cpp
    src/ui/CanvasInputShapes.cpp
    src/ui/CanvasInputText.cpp
    src/ui/CanvasRender.cpp
    src/ui/CanvasOverlays.cpp
    src/ui/CanvasNotes.cpp
    src/ui/CanvasSelection.cpp
    src/ui/CanvasInsertions.cpp
    src/ui/CanvasHandwriting.cpp
    src/ui/CanvasSteps.cpp
    src/ui/CanvasScenes.cpp
    src/ui/GpuCanvasSurface.h
    src/ui/GpuCanvasSurface.cpp
    src/ui/AudienceView.h
    src/ui/AudienceView.cpp
    src/ui/FloatingToolbar.h
    src/ui/FloatingToolbar.cpp
    src/ui/ToolbarLayout.cpp
    src/ui/ToolbarPopovers.cpp
    src/ui/DesignTokens.h
    src/ui/Motion.h
    src/ui/Motion.cpp
    src/ui/Notices.h
    src/ui/Notices.cpp
    src/ui/FileDialogs.h
    src/ui/FileDialogs.cpp
    src/ui/TouchInput.h
    src/ui/PenLiftFilter.cpp
    src/ui/TouchInput.cpp
    src/ui/CanvasPageSwipe.cpp
    src/ui/ToolShortcuts.h
    src/ui/editor/EditorTheme.h
    src/ui/editor/EditorTheme.cpp
    src/ui/editor/EditorColorPopover.h
    src/ui/editor/EditorColorPopover.cpp
    src/ui/editor/EditorBar.h
    src/ui/editor/EditorBar.cpp
    src/ui/editor/EditorToolsBar.h
    src/ui/editor/EditorToolsBar.cpp
    src/ui/editor/EditorOptionsBar.h
    src/ui/editor/EditorOptionsBar.cpp
    src/ui/editor/EditorOverlayPills.h
    src/ui/editor/EditorOverlayPills.cpp
    src/ui/editor/EditorSelectionItems.cpp
    src/ui/editor/EditorPenDrawing.h
    src/ui/editor/EditorPenDrawing.cpp
    src/ui/editor/EditorChrome.h
    src/ui/editor/EditorChrome.cpp
    src/ui/editor/EditorToolPanels.h
    src/ui/editor/EditorToolPanels.cpp
    src/ui/editor/EditorHandwritingPanel.h
    src/ui/editor/EditorHandwritingPanel.cpp
    src/ui/editor/EditorShapePanels.cpp
    src/ui/editor/EditorSidePanels.h
    src/ui/editor/EditorSidePanels.cpp
    src/ui/editor/EditorSheet.h
    src/ui/editor/EditorSheet.cpp
    src/ui/editor/EditorPageOps.h
    src/ui/editor/EditorPageThumbs.h
    src/ui/editor/EditorPageThumbs.cpp
    src/ui/editor/EditorPagesPopover.h
    src/ui/editor/EditorPagesPopover.cpp
    src/ui/editor/EditorPagesViewer.h
    src/ui/editor/EditorPagesViewer.cpp
    src/ui/editor/EditorExportSheet.h
    src/ui/editor/EditorExportSheet.cpp
    src/ui/editor/EditorMagnifier.h
    src/ui/editor/EditorMagnifier.cpp
    src/ui/editor/EditorAudioPanel.h
    src/ui/editor/EditorAudioPanel.cpp
    src/ui/editor/EditorLayersPopover.h
    src/ui/editor/EditorLayersPopover.cpp
    src/ui/editor/EditorStepsPanel.h
    src/ui/editor/EditorStepsPanel.cpp
    src/ui/editor/EditorPaperSheet.h
    src/ui/editor/EditorPaperSheet.cpp
    src/ui/editor/EditorModals.h
    src/ui/editor/EditorModals.cpp
    src/ui/UiIcons.h
    src/ui/UiIcons.cpp
    src/ui/home/HomePhoto.h
    src/ui/home/HomePhoto.cpp
    src/ui/home/HomeTheme.h
    src/ui/home/HomeTheme.cpp
    src/ui/home/HomeMotion.h
    src/ui/home/HomeMotion.cpp
    src/ui/home/HomeSidebar.h
    src/ui/home/HomeSidebar.cpp
    src/ui/home/HomeHeader.h
    src/ui/home/HomeHeader.cpp
    src/ui/home/LibraryObjects.h
    src/ui/home/LibraryObjects.cpp
    src/ui/home/ObjectCard.h
    src/ui/home/ObjectCard.cpp
    src/ui/home/LibraryViews.h
    src/ui/home/StoreCards.h
    src/ui/home/StoreCards.cpp
    src/ui/home/StorePackView.h
    src/ui/home/StorePackView.cpp
    src/ui/home/LibraryViews.cpp
    src/ui/home/FolderCards.h
    src/ui/home/FolderCards.cpp
    src/ui/home/NotebookCards.h
    src/ui/home/NotebookCards.cpp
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
    src/ui/home/MoveToSheet.h
    src/ui/home/MoveToSheet.cpp
    src/ui/home/UpdateBanner.h
    src/ui/home/UpdateBanner.cpp
    src/ui/HomeScreen.h
    src/ui/HomeScreen.cpp
    src/ui/HomeScreenActions.cpp
    src/ui/HomeScreenDragSelect.cpp
    src/ui/SplitReferencePane.h
    src/ui/SplitReferencePane.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/MainWindowSplit.cpp
    src/ui/MainWindowTabs.cpp
    src/ui/WacomPadListener.h
    src/ui/WacomPadListener.cpp
)

if(ANDROID)
    qt_add_executable(finily MANUAL_FINALIZATION ${FINILY_APP_SOURCES} src/ui/WelcomeScreen.h src/ui/WelcomeScreen.cpp)
else()
    add_executable(finily ${FINILY_APP_SOURCES})
    target_link_libraries(finily PRIVATE finily_welcome)
endif()
target_link_libraries(finily PRIVATE finily_engine Qt6::Widgets)
# Lienzo GPU opcional (FINILY_GPU_CANVAS=1).
find_package(Qt6 REQUIRED COMPONENTS OpenGL OpenGLWidgets)
target_link_libraries(finily PRIVATE Qt6::OpenGL Qt6::OpenGLWidgets)
target_compile_definitions(finily PRIVATE FINILY_HAS_GPU_CANVAS=1)
target_compile_definitions(finily PRIVATE FINILY_VERSION="${FINILY_FULL_VERSION}")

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
        resources/fonts/PatrickHand.ttf
        resources/fonts/DancingScript.ttf
)
qt_add_resources(finily_engine "finily_lexicon"
    PREFIX "/"
    FILES
        resources/lexicon/es_common.txt
        resources/lexicon/es_escolar.txt
)
# Pegatinas: BIG_RESOURCES las mete sin pasar por un .cpp enorme.
file(GLOB FINILY_PEGATINAS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/pegatinas/*/*.webp")
qt_add_resources(finily_engine "finily_pegatinas" BIG_RESOURCES
    PREFIX "/"
    FILES ${FINILY_PEGATINAS}
)
file(GLOB FINILY_ICON_FILES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/*/*.svg")
qt_add_resources(finily "finily_icons"
    PREFIX "/"
    FILES ${FINILY_ICON_FILES}
)

if(FINILY_DEV_SNAPSHOTS)
    target_compile_definitions(finily PRIVATE FINILY_DEV_SNAPSHOTS=1)
    target_sources(finily PRIVATE src/dev/Bench.cpp src/ui/ToolbarSnapshots.cpp)
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/finily-version.txt" "${PROJECT_VERSION}\n")

if(WIN32)
    target_link_libraries(finily_engine PUBLIC winmm)
    add_executable(finily-setup-ui WIN32 windows/InstallerWindow.cpp windows/finily.rc)
    target_link_libraries(finily-setup-ui PRIVATE finily_welcome Qt6::Svg user32)
    qt_add_resources(finily-setup-ui "finily_setup_logo"
        PREFIX "/setup" BASE "branding" FILES branding/finily-logo-b1.svg)
    qt_add_resources(finily-setup-ui "finily_setup_font"
        PREFIX "/setup" BASE "resources/fonts" FILES resources/fonts/InterVariable.ttf)
    if(MSVC)
        target_compile_options(finily-setup-ui PRIVATE /utf-8)
    else()
        target_compile_options(finily-setup-ui PRIVATE -Wall -Wextra)
    endif()
    target_sources(finily PRIVATE windows/finily.rc)
    set_target_properties(finily PROPERTIES WIN32_EXECUTABLE TRUE)
    install(TARGETS finily RUNTIME DESTINATION .)
elseif(ANDROID)
    include(android/finily-android.cmake)
elseif(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS finily RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES linux/finily.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES linux/finily-mime.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages RENAME finily.xml)
    install(FILES resources/icons/app/finily-app.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME finily.svg)
    file(GLOB FINILY_FONT_LICENSES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
         "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/*-OFL.txt")
    install(FILES LICENSE ${FINILY_FONT_LICENSES} DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily)
    install(FILES third_party/MicroTeX/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily RENAME MicroTeX-LICENSE.txt)
    install(FILES third_party/Clipper2/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily RENAME Clipper2-LICENSE.txt)
    install(FILES third_party/MicroTeX/res/lm-math/README DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/finily RENAME LatinModernMath-LICENSE.txt)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(finily_engine PRIVATE -Wall -Wextra)
    target_compile_options(finily PRIVATE -Wall -Wextra)
    target_compile_options(finily_welcome PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(finily_engine PRIVATE /utf-8)
    target_compile_options(finily PRIVATE /utf-8)
    target_compile_options(finily_welcome PRIVATE /utf-8)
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
    finily_add_test(test_user_templates tests/test_user_templates.cpp)
    finily_add_test(test_text_and_slides tests/test_text_and_slides.cpp)
    finily_add_test(test_math_render tests/test_math_render.cpp)
    finily_add_test(test_math_ocr tests/test_math_ocr.cpp)
    finily_add_test(test_handwriting_engine tests/test_handwriting_engine.cpp)
    finily_add_test(test_math_eval tests/test_math_eval.cpp)
    finily_add_test(test_smart_calc tests/test_smart_calc.cpp)
    finily_add_test(test_library_store tests/test_library_store.cpp)
    finily_add_test(test_store_catalog tests/test_store_catalog.cpp)
    target_compile_definitions(test_store_catalog PRIVATE FINILY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    finily_add_test(test_page_ops tests/test_page_ops.cpp)
    finily_add_test(test_updates tests/test_updates.cpp)
    finily_add_test(test_gpu_canvas tests/test_gpu_canvas.cpp)
    target_sources(test_gpu_canvas PRIVATE src/ui/GpuCanvasSurface.cpp)
    target_link_libraries(test_gpu_canvas PRIVATE Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets)
    target_compile_definitions(test_gpu_canvas PRIVATE FINILY_HAS_GPU_CANVAS=1)
    set_target_properties(test_gpu_canvas PROPERTIES AUTOMOC ON)
    # El lienzo real, con los objetos ya compilados de la app (sin compilarlos otra vez).
    get_target_property(FINILY_APP_LIBS finily LINK_LIBRARIES)
    foreach(name test_canvas_paint test_touch_input test_welcome test_tablet_welcome test_pen_release test_angles)
        finily_add_test(${name} tests/${name}.cpp)
        target_sources(${name} PRIVATE $<FILTER:$<TARGET_OBJECTS:finily>,EXCLUDE,/src/main\\.cpp|/src/dev/>)
        target_link_libraries(${name} PRIVATE ${FINILY_APP_LIBS})
        set_target_properties(${name} PROPERTIES AUTOMOC ON)
    endforeach()
    target_compile_definitions(test_canvas_paint PRIVATE FINILY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_sources(test_tablet_welcome PRIVATE src/ui/WelcomeScreen.h src/ui/WelcomeScreen.cpp)
endif()
