# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the installation prefix after cmake --install.
set(exe "")
if(WIN32)
  set(exe ".exe")
endif()
set(doc share/doc/opencim)
foreach(file IN ITEMS
    bin/content/opencim/scripts/game.script
    bin/content/opencim/scripts/environment.script
    bin/content/opencim/scripts/streets.script
    ${doc}/LICENSE ${doc}/README.md ${doc}/COMPATIBILITY.md ${doc}/THIRD_PARTY.md
    ${doc}/docs/MODDING.md ${doc}/docs/formats/README.md
    ${doc}/third-party-licenses/SDL.txt ${doc}/third-party-licenses/DearImGui.txt
    ${doc}/third-party-licenses/miniaudio.txt ${doc}/third-party-licenses/zlib.txt)
  file(SIZE "${CMAKE_CURRENT_BINARY_DIR}/${file}" size)
  if(size EQUAL 0)
    message(FATAL_ERROR "Empty installed file ${file}")
  endif()
endforeach()
foreach(program IN ITEMS opencim opencim-cli)
  execute_process(COMMAND "${CMAKE_CURRENT_BINARY_DIR}/bin/${program}${exe}" --help
                  COMMAND_ERROR_IS_FATAL ANY TIMEOUT 20 OUTPUT_QUIET)
endforeach()
