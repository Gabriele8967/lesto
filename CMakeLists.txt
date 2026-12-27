cmake_minimum_required(VERSION 3.21)
project(Lesto VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

include(GNUInstallDirs)
option(LESTO_BUILD_TESTS "Compila i test (richiede Qt6 Test)" ON)
option(LESTO_USE_PCRE2 "Usa libpcre2-8 diretta se presente" ON)

if(APPLE)
  # Rileva automaticamente i prefissi Homebrew (Apple Silicon / Intel) dopo eventuali CMAKE_PREFIX_PATH dell'utente.
  foreach(_brew_prefix /opt/homebrew /usr/local)
    if(EXISTS "${_brew_prefix}")
      list(APPEND CMAKE_PREFIX_PATH "${_brew_prefix}")
      foreach(_brew_pkg qtbase qtsvg qtwebengine qscintilla2 libvterm pcre2)
        if(EXISTS "${_brew_prefix}/opt/${_brew_pkg}")
          list(APPEND CMAKE_PREFIX_PATH "${_brew_prefix}/opt/${_brew_pkg}")
        endif()
      endforeach()
    endif()
  endforeach()
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Concurrent Pdf Svg)
if(LESTO_BUILD_TESTS)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
endif()

# QScintilla non fornisce un file di configurazione CMake: lo cerchiamo a mano.
find_path(QSCINTILLA_INCLUDE_DIR Qsci/qsciscintilla.h
  HINTS ${Qt6Core_INCLUDE_DIRS} /usr/include/x86_64-linux-gnu/qt6 /usr/include/qt6)
find_library(QSCINTILLA_LIBRARY NAMES qscintilla2_qt6 qscintilla2-qt6)
if(NOT QSCINTILLA_INCLUDE_DIR OR NOT QSCINTILLA_LIBRARY)
  message(FATAL_ERROR "QScintilla per Qt 6 non trovato (pacchetto libqscintilla2-qt6-dev)")
endif()

find_path(LIBVTERM_INCLUDE_DIR vterm.h HINTS /usr/include)
find_library(LIBVTERM_LIBRARY NAMES vterm)
if(NOT LIBVTERM_INCLUDE_DIR OR NOT LIBVTERM_LIBRARY)
  message(FATAL_ERROR "libvterm non trovato (pacchetto libvterm-dev)")
endif()

# PCRE2-8 opzionale (presente con libglib2.0-dev / qt6-base-dev su Ubuntu 24.04):
# consente ricerca regex UTF-8 JIT con limiti rigorosi su backtracking/profondità.
if(LESTO_USE_PCRE2)
  find_path(PCRE2_INCLUDE_DIR pcre2.h HINTS /usr/include)
  find_library(PCRE2_LIBRARY NAMES pcre2-8)
endif()

add_library(lesto_core STATIC
  src/AutoIndent.cpp
  src/BottomPanel.cpp
  src/CodeLexer.cpp
  src/CursorStatus.cpp
  src/CompletionIndex.cpp
  src/DiffView.cpp
  src/DocumentController.cpp
  src/DocumentDialogs.cpp
  src/EditorTabStrip.cpp
  src/FileExplorer.cpp
  src/FindReplaceBar.cpp
  src/FocusCoordinator.cpp
  src/FormulaLibrary.cpp
  src/FormulaPalette.cpp
  src/Icons.cpp
  src/ImageDocumentTab.cpp
  src/GitClient.cpp
  src/GitPanel.cpp
  src/LanguageDetector.cpp
  src/LanguageProfile.cpp
  src/LanguageSelector.cpp
  src/LatexContext.cpp
  src/LatexCoordinator.cpp
  src/LatexEditor.cpp
  src/LatexProject.cpp
  src/LatexTyping.cpp
  src/LogParser.cpp
  src/LspClient.cpp
  src/MainWindow.cpp
  src/MarkdownCoordinator.cpp
  src/MarkdownPreviewPane.cpp
  src/MemoryTrim.cpp
  src/NotificationBanners.cpp
  src/OutlinePanel.cpp
  src/PdfCoordinator.cpp
  src/PdfDocumentTab.cpp
  src/PdfPreviewPane.cpp
  src/PdfView.cpp
  src/PreviewController.cpp
  src/ProjectContext.cpp
  src/ProjectMirror.cpp
  src/PtyProcess.cpp
  src/QuickOpenDialog.cpp
  src/RunController.cpp
  src/SearchPanel.cpp
  src/SessionCoordinator.cpp
  src/SessionManager.cpp
  src/SpellChecker.cpp
  src/SyncTex.cpp
  src/TerminalWidget.cpp
  src/ThemeManager.cpp
  src/TimingLog.cpp
  src/WordWrapCoordinator.cpp
  src/WorkspaceRunCoordinator.cpp
  src/WorkspaceSidebar.cpp
)
qt_add_resources(lesto_core "lesto_icons" PREFIX "/" BASE resources FILES
  resources/icons/dark/close.svg resources/icons/dark/close-hover.svg resources/icons/dark/check.svg
  resources/icons/dark/chevron-down.svg resources/icons/dark/chevron-right.svg
  resources/icons/light/close.svg resources/icons/light/close-hover.svg resources/icons/light/check.svg
  resources/icons/light/chevron-down.svg resources/icons/light/chevron-right.svg
  resources/app/lesto.svg
  resources/formule/informatica-teorica.txt)
target_include_directories(lesto_core PUBLIC src ${QSCINTILLA_INCLUDE_DIR} ${LIBVTERM_INCLUDE_DIR})
target_link_libraries(lesto_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Concurrent Qt6::Pdf Qt6::Svg ${QSCINTILLA_LIBRARY} ${LIBVTERM_LIBRARY})
if(LESTO_USE_PCRE2 AND PCRE2_INCLUDE_DIR AND PCRE2_LIBRARY)
  target_include_directories(lesto_core PRIVATE ${PCRE2_INCLUDE_DIR})
  target_link_libraries(lesto_core PRIVATE ${PCRE2_LIBRARY})
  target_compile_definitions(lesto_core PRIVATE LESTO_HAVE_PCRE2=1)
endif()
target_compile_options(lesto_core PRIVATE -Wall -Wextra)

add_executable(lesto src/main.cpp)
target_link_libraries(lesto PRIVATE lesto_core)

target_compile_definitions(lesto_core PUBLIC
  LESTO_SOURCE_SAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/samples"
  LESTO_INSTALLED_SAMPLES_DIR="${CMAKE_INSTALL_FULL_DATADIR}/lesto/samples")

install(TARGETS lesto RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES samples/dimostrazione.tex samples/riferimenti.bib
  DESTINATION ${CMAKE_INSTALL_DATADIR}/lesto/samples)
if(UNIX AND NOT APPLE)
  install(FILES packaging/lesto.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES resources/app/lesto.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
  install(FILES packaging/io.lesto.Lesto.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
endif()

# Packaging (CPack: TGZ, più DEB su Linux)
set(CPACK_PACKAGE_NAME "lesto")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "IDE desktop leggero per codice e LaTeX")
set(CPACK_PACKAGE_CONTACT "Lesto Maintainers")
if(APPLE)
  set(CPACK_GENERATOR "TGZ")
else()
  set(CPACK_GENERATOR "TGZ;DEB")
  set(CPACK_DEBIAN_PACKAGE_SECTION "devel")
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT) # nome standard: lesto_<versione>_<arch>.deb
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "git, ripgrep, gcc, python3, latexmk, texlive-latex-base, libhunspell-1.7-0, hunspell-it")
endif()
include(CPack)

if(NOT LESTO_BUILD_TESTS)
  return()
endif()

enable_testing()

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME unit_tests COMMAND unit_tests)

add_executable(phase0_scenario tests/phase0_scenario.cpp)
target_link_libraries(phase0_scenario PRIVATE lesto_core Qt6::Test)
add_test(NAME phase0_scenario COMMAND phase0_scenario)

add_executable(phase1_tests tests/phase1_tests.cpp)
target_link_libraries(phase1_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME phase1_tests COMMAND phase1_tests)

add_executable(phase2_tests tests/phase2_tests.cpp)
target_link_libraries(phase2_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME phase2_tests COMMAND phase2_tests)

add_executable(phase3_tests tests/phase3_tests.cpp)
target_link_libraries(phase3_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME phase3_tests COMMAND phase3_tests)

add_executable(phase4_tests tests/phase4_tests.cpp)
target_link_libraries(phase4_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME phase4_tests COMMAND phase4_tests)

add_executable(regression_tests tests/regression_tests.cpp)
target_link_libraries(regression_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME regression_tests COMMAND regression_tests)

add_executable(phase2_all_languages_live tests/phase2_all_languages_live.cpp)
target_link_libraries(phase2_all_languages_live PRIVATE lesto_core Qt6::Test)
add_test(NAME phase2_all_languages_live COMMAND phase2_all_languages_live)

add_executable(item10_edgecases_tests tests/item10_edgecases_tests.cpp)
target_link_libraries(item10_edgecases_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME item10_edgecases_tests COMMAND item10_edgecases_tests)

add_executable(language_indent_tests tests/language_indent_tests.cpp)
target_link_libraries(language_indent_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME language_indent_tests COMMAND language_indent_tests)

add_executable(arch_migration_tests tests/arch_migration_tests.cpp)
target_link_libraries(arch_migration_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME arch_migration_tests COMMAND arch_migration_tests)

add_executable(find_edit_tests tests/find_edit_tests.cpp)
target_link_libraries(find_edit_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME find_edit_tests COMMAND find_edit_tests)

add_executable(pdf_markdown_wrap_tests tests/pdf_markdown_wrap_tests.cpp)
target_link_libraries(pdf_markdown_wrap_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME pdf_markdown_wrap_tests COMMAND pdf_markdown_wrap_tests)

# Non è un test: stampa la memoria usata in uno scenario fisso.
add_executable(memory_report tests/memory_report.cpp)
target_link_libraries(memory_report PRIVATE lesto_core)

add_executable(latex_writing_tests tests/latex_writing_tests.cpp)
target_link_libraries(latex_writing_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME latex_writing_tests COMMAND latex_writing_tests)
add_executable(overleaf_parity_tests tests/overleaf_parity_tests.cpp)
target_link_libraries(overleaf_parity_tests PRIVATE lesto_core Qt6::Test)
add_test(NAME overleaf_parity_tests COMMAND overleaf_parity_tests)

add_executable(bench_suite tests/bench_suite.cpp)
target_link_libraries(bench_suite PRIVATE lesto_core Qt6::Test)

add_executable(gui_visual_check tests/gui_visual_check.cpp)
target_link_libraries(gui_visual_check PRIVATE lesto_core Qt6::Test)

set_tests_properties(unit_tests phase0_scenario phase1_tests phase2_tests phase3_tests phase4_tests regression_tests phase2_all_languages_live item10_edgecases_tests language_indent_tests arch_migration_tests find_edit_tests pdf_markdown_wrap_tests latex_writing_tests overleaf_parity_tests PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
