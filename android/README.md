# RomM kit for Android

The RomM integration shared by emulator apps: sign-in, the RomM library, covers, save sync with
the save picker, cache settings and the streaming stats panel. An app adds RomM-On-Demand as a
submodule and wires in two pieces:

- `kit/`, a Gradle library module (Kotlin package `io.github.theprismsystem.romm`). Include it from
  `settings.gradle.kts` and depend on `project(":romm-kit")`. The host supplies the Android Gradle
  plugin, Kotlin and the kotlinx-serialization plugin (AGP 8 with `kotlin-android`, or AGP 9 with
  built-in Kotlin). The kit needs `minSdk` 26.
- `native/`, compiled into the host's own JNI library:

  ```cmake
  include(<RomM-On-Demand>/android/native/RomMKit.cmake)
  romm_kit_add(<jni target> <path to libromm.so>)
  ```

`build-libromm.sh <abi> <sdk dir>` builds `libromm.so` into `<sdk dir>/lib/<abi>/`; the host packs
that folder into its APK (`jniLibs`) and links its JNI library against the same file.

The host implements `RomMHost` (where its files live, which RomM platforms it plays, how to rescan
its game list) and, for save sync, a `SaveAdapter` (where a game's save lives).
