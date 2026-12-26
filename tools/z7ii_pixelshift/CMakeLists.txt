cmake_minimum_required(VERSION 3.20)
project(z7ii_pixelshift C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG")
add_compile_options(-Wall -Wextra)

# Detect host architecture (Intel or Apple Silicon) for the summary and tuning.
execute_process(COMMAND uname -m OUTPUT_VARIABLE Z7PS_HOST_ARCH OUTPUT_STRIP_TRAILING_WHITESPACE)
message(STATUS "z7ii-pixelshift host architecture: ${Z7PS_HOST_ARCH}")
if(WIN32)
  message(STATUS "z7ii-pixelshift uses the Windows target's baseline instruction set")
elseif(Z7PS_HOST_ARCH STREQUAL "arm64")
  add_compile_options(-mcpu=apple-m1)
else()
  add_compile_options(-march=native)
endif()

# Sanitizer build (opt in): for example -DZ7PS_SANITIZE=address,undefined or
# -DZ7PS_SANITIZE=integer,implicit-conversion,undefined (README, "Sanitizers and fuzzing").
set(Z7PS_SANITIZE "" CACHE STRING "clang -fsanitize= list for every target (empty = off)")
if(Z7PS_SANITIZE)
  add_compile_options(-fsanitize=${Z7PS_SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${Z7PS_SANITIZE})
endif()

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../extensions/plugins/pixel_merge/core)

# Portable core: the exact sources that build into the camera module.
file(GLOB PS_CORE_SOURCES CONFIGURE_DEPENDS ${CORE_DIR}/*.c)
add_library(ps_core STATIC ${PS_CORE_SOURCES})
target_include_directories(ps_core PUBLIC ${CORE_DIR})
# The core must not need libc: build it freestanding on the desktop too.
target_compile_options(ps_core PRIVATE -ffreestanding -fno-builtin -Wconversion -Wno-sign-conversion)

# LibRaw (optional): used only to decode a real NEF as a synthetic scene and for cross-checks.
find_package(PkgConfig)
if(PkgConfig_FOUND)
  pkg_check_modules(LIBRAW libraw)
endif()

file(GLOB Z7PS_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)
list(REMOVE_ITEM Z7PS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.c)
add_library(z7ps STATIC ${Z7PS_SOURCES})
target_include_directories(z7ps PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CORE_DIR})
target_link_libraries(z7ps PUBLIC ps_core m)
find_package(Threads REQUIRED)
target_link_libraries(z7ps PUBLIC Threads::Threads)
if(LIBRAW_FOUND)
  target_compile_definitions(z7ps PUBLIC Z7PS_HAVE_LIBRAW=1)
  target_include_directories(z7ps PRIVATE ${LIBRAW_INCLUDE_DIRS})
  target_link_directories(z7ps PUBLIC ${LIBRAW_LIBRARY_DIRS})
  target_link_libraries(z7ps PUBLIC ${LIBRAW_LIBRARIES})
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/main.c)
  add_executable(z7ii-pixelshift src/main.c)
  target_link_libraries(z7ii-pixelshift PRIVATE z7ps)
  if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_link_options(z7ii-pixelshift PRIVATE -static)
  endif()
endif()

enable_testing()
file(GLOB Z7PS_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c)
foreach(t ${Z7PS_TESTS})
  get_filename_component(name ${t} NAME_WE)
  add_executable(${name} ${t})
  target_link_libraries(${name} PRIVATE z7ps)
  add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(${name} PROPERTIES TIMEOUT 900)
endforeach()

# Camera merge and alignment headers use the SDK.
foreach(name test_nef_io test_placement test_camera_bands)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../extensions/sdk/abi
                             ${CMAKE_CURRENT_SOURCE_DIR}/../../extensions/sdk/core)
endforeach()

# The generated lens table (core/ps_lens_db.h) must match its inputs. test_lens also gets a
# table generated from a made-up fixture (vignetting, TCA, distortion) in the build directory.
find_package(Python3 COMPONENTS Interpreter)
file(GLOB Z7PS_LENSFUN_XML CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/data/lensfun/*.xml)
if(Python3_Interpreter_FOUND)
  add_test(NAME lens_table_up_to_date
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_lens_table.py --check
                   --lenses ${CMAKE_CURRENT_SOURCE_DIR}/data/lenses.json
                   --lensfun ${Z7PS_LENSFUN_XML}
                   --output ${CORE_DIR}/ps_lens_db.h)
  set(Z7PS_LENS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/generated/ps_lens_fixture_db.h)
  add_custom_command(OUTPUT ${Z7PS_LENS_FIXTURE}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/generated
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_lens_table.py
            --lenses ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/lens_fixture.json
            --lensfun ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/lensfun_fixture.xml
            --symbol ps_lens_fixture_db --output ${Z7PS_LENS_FIXTURE}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_lens_table.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/lens_fixture.json
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/lensfun_fixture.xml
    COMMENT "lens fixture table" VERBATIM)
  add_custom_target(lens_fixture DEPENDS ${Z7PS_LENS_FIXTURE})
  if(TARGET test_lens)
    add_dependencies(test_lens lens_fixture)
    target_include_directories(test_lens PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_compile_definitions(test_lens PRIVATE Z7PS_HAVE_LENS_FIXTURE=1)
  endif()
endif()

# CLI smoke tests: small in-memory synthetic bursts through every core mode and the
# reference. --require ALG:PSNR:ALIGN_RMS:MTF50 (PSNR of the static part with --motion; every
# frame must be used). Floors sit about 3 dB under the observed PSNR (fast/adaptive/handheld/
# reference: 4f 51.7/48.5/48.5/33.6, 16f 50.8/49.1/49.1/34.5; static part with motion:
# adaptive/reference 4f 47.8/32.7, 16f 48.3/33.6). Alignment RMS 0.08 px (core) and 0.15 px
# (reference) against 0.01-0.09 observed.
if(TARGET z7ii-pixelshift)
  set(Z7PS_REQ_4 --require fast:48:0.08:0.33 --require adaptive:45:0.08:0.33
                 --require handheld:45:0.08:0.33 --require reference:30.5:0.15:0.33)
  set(Z7PS_REQ_4_motion --require adaptive:44.5:0.08:0.33 --require handheld:44.5:0.08:0.33
                        --require reference:29.5:0.15:0.33)
  set(Z7PS_REQ_16 --require fast:47.5:0.08:0.13 --require adaptive:46:0.08:0.16
                  --require handheld:46:0.08:0.16 --require reference:31.5:0.15:0.15)
  set(Z7PS_REQ_16_motion --require adaptive:45:0.08:0.16 --require handheld:45:0.08:0.16
                         --require reference:30.5:0.15:0.15)
  foreach(n 4 16)
    add_test(NAME smoke_eval_${n} COMMAND z7ii-pixelshift eval --small --frames ${n} --iso 100
             --algorithms fast,adaptive,handheld,reference --quiet ${Z7PS_REQ_${n}})
    add_test(NAME smoke_eval_${n}_motion COMMAND z7ii-pixelshift eval --small --frames ${n} --iso 100 --motion
             --algorithms fast,adaptive,handheld,reference --quiet ${Z7PS_REQ_${n}_motion})
    set_tests_properties(smoke_eval_${n} smoke_eval_${n}_motion PROPERTIES TIMEOUT 300)
  endforeach()
  # legacy needs the full Z 7II geometry: 4 in-memory frames, about 20 s and 1.4 GB of RAM
  add_test(NAME smoke_eval_legacy_full COMMAND z7ii-pixelshift eval --full --frames 4 --iso 100
           --algorithms legacy --quiet --require legacy:48.5:0.1:0.33)
  set_tests_properties(smoke_eval_legacy_full PROPERTIES TIMEOUT 600)
  add_test(NAME smoke_cli_usage COMMAND z7ii-pixelshift --help)
  add_test(NAME smoke_cli_licenses COMMAND z7ii-pixelshift licenses)
  set_tests_properties(smoke_cli_licenses PROPERTIES PASS_REGULAR_EXPRESSION "CC BY-SA 3.0.*Lensfun")
  add_test(NAME smoke_cli_lenscal_needs_input COMMAND z7ii-pixelshift lenscal --model X --focal 35)
  set_tests_properties(smoke_cli_lenscal_needs_input PROPERTIES WILL_FAIL TRUE)
  add_test(NAME smoke_cli_bad_option COMMAND z7ii-pixelshift merge --bogus)
  set_tests_properties(smoke_cli_bad_option PROPERTIES WILL_FAIL TRUE)
  if(LIBRAW_FOUND)
    # --order entries index the input list: an out-of-range first entry is refused before any
    # file is opened (FILE@N names a shot without reading the file)
    add_test(NAME smoke_cli_wrap_order_range COMMAND z7ii-pixelshift wrap --output .
             --order 5,0 a.nef@0 b.nef@0)
    set_tests_properties(smoke_cli_wrap_order_range PROPERTIES PASS_REGULAR_EXPRESSION "not a permutation")
  endif()
  # What is already on disk survives failed, refused and temporary outputs; a report that
  # cannot be written is an error. merge and synth need the template NEF (skipped without it).
  if(NOT WIN32)
    foreach(part small merge synth)
      add_test(NAME smoke_cli_outputs_${part} COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_outputs.sh
               $<TARGET_FILE:z7ii-pixelshift> ${part})
      set_tests_properties(smoke_cli_outputs_${part} PROPERTIES TIMEOUT 900)
    endforeach()
  endif()
  # End to end from full-size NEF files (writes ~350 MB temporarily, deletes it): opt in.
  option(Z7PS_E2E "add the full-size NEF -> DNG end-to-end test" OFF)
  if(Z7PS_E2E)
    add_test(NAME e2e_small COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e_small.sh
             $<TARGET_FILE:z7ii-pixelshift>)
    set_tests_properties(e2e_small PROPERTIES TIMEOUT 1800)
  endif()
  # Camera module checks (scripts/module_image/run.sh: full Z72APP.BIN build, loader rules,
  # emulated start-up label tables; needs Homebrew llvm, lld and qemu, exit 77 = skipped) and
  # the lens_exif rewrite fuzz (scripts/lens_exif_harness/fuzz.sh): opt in.
  option(Z7PS_MODULE_CHECKS "add the camera module image check and the lens_exif rewrite fuzz" OFF)
  if(Z7PS_MODULE_CHECKS)
    add_test(NAME module_image COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/module_image/run.sh)
    set_tests_properties(module_image PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
    add_test(NAME lens_exif_fuzz COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/lens_exif_harness/fuzz.sh
             ${CMAKE_CURRENT_BINARY_DIR}/lens_exif_fuzz 500 1)
    set_tests_properties(lens_exif_fuzz PROPERTIES TIMEOUT 900)
  endif()
  # Static stack budget of the camera module's native tasks (8 KiB each): builds every module
  # unit with the module flags (needs upstream clang/LLVM, about 30 s; exit 2 = not found,
  # skipped): opt in.
  option(Z7PS_STACK "add the camera task stack budget check (scripts/check_stack.sh)" OFF)
  if(Z7PS_STACK)
    add_test(NAME camera_stack_budget COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_stack.sh)
    set_tests_properties(camera_stack_budget PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 2)
  endif()
  # Real-data alignment regression on public CC0 pixel-shift raws of other cameras (needs
  # LibRaw; raw files from a local cache, downloaded only with Z7PS_REALDATA_DOWNLOAD=1;
  # exit 77 = skipped): opt in.
  option(Z7PS_REALDATA "add the real-data alignment regression (scripts/realdata_regression.sh)" OFF)
  if(Z7PS_REALDATA)
    add_test(NAME realdata_regression COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/realdata_regression.sh
             $<TARGET_FILE:z7ii-pixelshift>)
    set_tests_properties(realdata_regression PROPERTIES TIMEOUT 3600 SKIP_RETURN_CODE 77)
  endif()
  # libFuzzer targets (fuzz/): build and run each one for Z7PS_FUZZ_SECONDS (needs an upstream
  # clang with libFuzzer, Homebrew llvm on macOS; exit 77 = skipped): opt in.
  option(Z7PS_FUZZ "add the libFuzzer smoke run (fuzz/run.sh)" OFF)
  set(Z7PS_FUZZ_SECONDS 30 CACHE STRING "seconds per fuzz target in the fuzz_smoke test")
  if(Z7PS_FUZZ)
    add_test(NAME fuzz_smoke COMMAND ${CMAKE_COMMAND} -E env FUZZ_SECONDS=${Z7PS_FUZZ_SECONDS}
             ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/run.sh ${CMAKE_CURRENT_BINARY_DIR}/fuzz)
    set_tests_properties(fuzz_smoke PROPERTIES TIMEOUT 3600 SKIP_RETURN_CODE 77)
  endif()
  # Card and power fault tests of the camera code (pixel_merge, lens_exif) on a simulated card;
  # needs a Z 7II NEF (Z7PS_TEMPLATE; exit 77 = skipped) and about 2 GB of scratch: opt in.
  option(Z7PS_CARD_FAULTS "add the card and power fault tests (scripts/card_fault_harness)" OFF)
  if(Z7PS_CARD_FAULTS)
    add_test(NAME card_faults COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/card_fault_harness/run.sh
             ${CMAKE_CURRENT_BINARY_DIR}/card_faults)
    set_tests_properties(card_faults PROPERTIES TIMEOUT 3600 SKIP_RETURN_CODE 77)
  endif()
  # Module loader file checks (host/host.c) under ASan/UBSan, a few seconds.
  add_test(NAME host_loader_fuzz COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/host_loader_fuzz/run.sh 20000)
  set_tests_properties(host_loader_fuzz PROPERTIES TIMEOUT 300
                       PASS_REGULAR_EXPRESSION "all checks held")
  # Whole pixel shift series (extensions/plugins/pixel_shift/capture.c) against a simulated
  # sensor, shutter and live view, a second.
  add_test(NAME pixel_shift_series COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/series_harness/run.sh)
  set_tests_properties(pixel_shift_series PROPERTIES TIMEOUT 120
                       PASS_REGULAR_EXPRESSION "series harness: OK")
  # Emulated Z 7II boots with the module (qemu-expeed, stock firmware members from a local
  # copy; exit 77 = skipped when they are not configured, see emu/boot/boot_test.sh): opt in.
  option(Z7PS_EMU_BOOT "add the emulated camera boot test (emu/boot/boot_test.sh)" OFF)
  if(Z7PS_EMU_BOOT)
    add_test(NAME emu_boot COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/emu/boot/boot_test.sh
             ${CMAKE_CURRENT_BINARY_DIR}/emu_boot)
    set_tests_properties(emu_boot PROPERTIES TIMEOUT 36000 SKIP_RETURN_CODE 77)
  endif()
endif()
