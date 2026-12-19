get_filename_component(worker "${CMAKE_CURRENT_SOURCE_DIR}/../../workers" ABSOLUTE)
set(framework "$ENV{SystemRoot}/Microsoft.NET/Framework64/v4.0.30319")
set(metadata "$ENV{SystemRoot}/System32/WinMetadata")
if(NOT EXISTS "${framework}/csc.exe" OR NOT EXISTS "${framework}/mscoree.tlb" OR
   NOT EXISTS "${framework}/mscorlib.tlb" OR NOT EXISTS "${metadata}/Windows.Media.winmd")
  message(FATAL_ERROR "Building embedded OCR requires Windows 11 x64 with .NET Framework 4.8")
endif()
set(refs /r:System.Web.Extensions.dll /r:System.Runtime.dll /r:System.Runtime.InteropServices.WindowsRuntime.dll
         /r:System.Runtime.WindowsRuntime.dll)
foreach(ns Foundation Media Storage Graphics Globalization)
  list(APPEND refs "/r:${metadata}/Windows.${ns}.winmd")
endforeach()
set(sources Wire.cs WindowsWorker.cs Providers.cs Panel.cs)
list(TRANSFORM sources PREPEND "${worker}/" OUTPUT_VARIABLE inputs)
set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
set(image "${out_dir}/LightSnap.Ocr.bin")
# Refresh the RC input when the managed assembly changes, including on
# generators where the resource compiler does not track RCDATA dependencies.
add_custom_command(OUTPUT "${out_dir}/Ocr.rc" "${image}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
  COMMAND "${framework}/csc.exe" /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001
          "/out:${image}" ${refs} ${sources}
  COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/Ocr.rc" "${out_dir}/Ocr.rc"
  DEPENDS ${inputs} "${CMAKE_CURRENT_SOURCE_DIR}/Ocr.rc"
  WORKING_DIRECTORY "${worker}"
  VERBATIM)
add_library(SnapOcrResource OBJECT "${out_dir}/Ocr.rc")
target_include_directories(SnapOcrResource PRIVATE "${out_dir}")
add_library(SnapOcrClient STATIC Ocr.cpp Host.cpp)
target_include_directories(SnapOcrClient PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/.." PRIVATE "${framework}")
target_link_libraries(SnapOcrClient PRIVATE user32 oleaut32 advapi32 shell32 INTERFACE "$<TARGET_OBJECTS:SnapOcrResource>")
if(BUILD_TESTING)
  target_compile_definitions(SnapOcrClient PRIVATE SNAP_TEST_OCR_OVERRIDE)
  set(tests "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/ocr")
  set(runner "${out_dir}/OcrTests.exe")
  add_custom_command(OUTPUT "${runner}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
    COMMAND "${framework}/csc.exe" /nologo /platform:x64 /optimize+ /codepage:65001
            "/out:${runner}" /r:System.Web.Extensions.dll Wire.cs Providers.cs "..\\tests\\ocr\\OcrTests.cs"
    DEPENDS "${worker}/Wire.cs" "${worker}/Providers.cs" "${tests}/OcrTests.cs"
    WORKING_DIRECTORY "${worker}"
    VERBATIM)
  add_custom_target(OcrTests ALL DEPENDS "${runner}")
  add_test(NAME ocr.protocol COMMAND "${runner}" "$<TARGET_FILE:SnapLite>")
endif()
