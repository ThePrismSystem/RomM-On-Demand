# The RomM kit's native side, compiled into a host app's own JNI library.
#
#   include(<RomM-On-Demand>/android/native/RomMKit.cmake)
#   romm_kit_add(<target> <path to libromm.so>)
#
# libromm.so comes from android/build-libromm.sh; the host packs the same file into its APK.

function(romm_kit_add target libromm)
  if(NOT EXISTS "${libromm}")
    message(FATAL_ERROR "${libromm} not found. Run RomM-On-Demand/android/build-libromm.sh first.")
  endif()
  set(kit "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  add_library(romm_engine SHARED IMPORTED)
  set_target_properties(romm_engine PROPERTIES IMPORTED_LOCATION "${libromm}")
  target_sources(${target} PRIVATE
    "${kit}/RomMEngine.cpp"
    "${kit}/RomMJni.cpp"
    "${kit}/RomMLaunch.cpp"
    "${kit}/RomMStreamStats.cpp"
    "${kit}/RomMWait.cpp"
  )
  target_include_directories(${target} PRIVATE "${kit}/../../include" "${kit}")
  target_link_libraries(${target} PRIVATE romm_engine)
endfunction()
