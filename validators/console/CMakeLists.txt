cmake_minimum_required(VERSION 3.20)
project(RomMConsoleValidator C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(RomM CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
add_executable(romm-validator main.cpp
    ../shared/validator_checks.cpp ../shared/hash/md5.cpp ../shared/hash/sha1.cpp)
target_include_directories(romm-validator PRIVATE "../shared/vendor")
set(BRAND_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_include_directories(romm-validator PRIVATE "${BRAND_DIR}")
target_link_libraries(romm-validator PRIVATE RomM::romm nlohmann_json::nlohmann_json)
if(ROMM_TARGET STREQUAL "switch")
    find_package(ZLIB REQUIRED)
    target_link_libraries(romm-validator PRIVATE nx CURL::libcurl ZLIB::ZLIB)
    find_program(NACPTOOL nacptool HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    set(VALIDATOR_NACP "${CMAKE_CURRENT_BINARY_DIR}/validator.nacp")

    add_custom_command(
        OUTPUT "${VALIDATOR_NACP}"
        COMMAND "${NACPTOOL}" --create
            "RomM-On-Demand Validator"
            "joonboi"
            "1.2.0"
            "${VALIDATOR_NACP}"
        DEPENDS "${CMAKE_CURRENT_LIST_FILE}"
        COMMENT "Generating Switch validator metadata"
        VERBATIM)

    add_custom_target(validator-nacp DEPENDS "${VALIDATOR_NACP}")
    add_dependencies(romm-validator validator-nacp)

    nx_create_nro(romm-validator
        NACP "${VALIDATOR_NACP}"
        ICON "${BRAND_DIR}/icon.jpg")
else()
    message(FATAL_ERROR "Unsupported validator target")
endif()


# Switch diagnostic validator requires direct SQLite API access.
if(ROMM_TARGET STREQUAL "switch")
    target_include_directories(romm-validator PRIVATE
        "${SQLite3_INCLUDE_DIR}"
    )
endif()


find_package(Freetype REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(VALIDATOR_FREETYPE REQUIRED freetype2)
target_link_directories(romm-validator PRIVATE ${VALIDATOR_FREETYPE_STATIC_LIBRARY_DIRS})
target_link_libraries(romm-validator PRIVATE Freetype::Freetype ${VALIDATOR_FREETYPE_STATIC_LIBRARIES})
enable_language(ASM)
set(FONT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../branding/fonts")
set(FONT_ASM "${CMAKE_CURRENT_BINARY_DIR}/validator-fonts.S")
file(WRITE "${FONT_ASM}" ".section .rodata\n")
foreach(kind regular bold mono)
    if(kind STREQUAL "regular")
        set(font NotoSans-Regular.ttf)
    elseif(kind STREQUAL "bold")
        set(font NotoSans-Bold.ttf)
    else()
        set(font NotoSansMono-Regular.ttf)
    endif()
    file(APPEND "${FONT_ASM}"
        ".balign 16\n.global romm_font_${kind}_start\nromm_font_${kind}_start:\n.incbin \"${FONT_DIR}/${font}\"\n.global romm_font_${kind}_end\nromm_font_${kind}_end:\n")
endforeach()
target_sources(romm-validator PRIVATE "${FONT_ASM}")
set_property(SOURCE "${FONT_ASM}" PROPERTY OBJECT_DEPENDS
    "${FONT_DIR}/NotoSans-Regular.ttf;${FONT_DIR}/NotoSans-Bold.ttf;${FONT_DIR}/NotoSansMono-Regular.ttf")
