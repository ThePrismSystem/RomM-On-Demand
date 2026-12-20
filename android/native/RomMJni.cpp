// SPDX-License-Identifier: GPL-2.0-or-later

// Exposes the RomM-On-Demand engine (libromm.so) to the kit's Kotlin side
// (io.github.theprismsystem.romm.RomMNative). Streaming itself lives in RomMEngine.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <jni.h>
#include <romm/romm.h>

#include "RomMEngine.h"

namespace
{
// Attempts at the JSON two-call contract before giving up; data changing between the size query
// and the copy is the only reason a retry is needed.
constexpr int JSON_ATTEMPTS = 4;
constexpr jint NO_ENGINE = ROMM_ERROR_INVALID_STATE;
std::mutex s_engine_mutex;

// JNI's own UTF-8 functions use modified UTF-8, which differs from real UTF-8 outside the BMP,
// so strings cross as UTF-16.
std::string FromJString(JNIEnv* env, jstring string)
{
  if (!string)
    return {};
  const jsize length = env->GetStringLength(string);
  const jchar* chars = env->GetStringChars(string, nullptr);
  std::string out;
  out.reserve(length);
  for (jsize i = 0; i < length; ++i)
  {
    std::uint32_t c = chars[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < length && chars[i + 1] >= 0xDC00 && chars[i + 1] < 0xE000)
      c = 0x10000 + ((c - 0xD800) << 10) + (chars[++i] - 0xDC00);
    else if (c >= 0xD800 && c < 0xE000)
      c = 0xFFFD;
    if (c < 0x80)
    {
      out.push_back(static_cast<char>(c));
    }
    else if (c < 0x800)
    {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    else if (c < 0x10000)
    {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    else
    {
      out.push_back(static_cast<char>(0xF0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  env->ReleaseStringChars(string, chars);
  return out;
}

jstring ToJString(JNIEnv* env, std::string_view text)
{
  std::u16string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();)
  {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    const int extra = lead < 0x80 ? 0 : (lead >> 5) == 0x6 ? 1 : (lead >> 4) == 0xE ? 2 : (lead >> 3) == 0x1E ? 3 : -1;
    std::uint32_t c = 0xFFFD;
    if (extra >= 0 && i + extra < text.size())
    {
      c = extra == 0 ? lead : lead & (0x3F >> extra);
      bool valid = true;
      for (int k = 1; k <= extra; ++k)
      {
        const unsigned char next = static_cast<unsigned char>(text[i + k]);
        valid = valid && (next & 0xC0) == 0x80;
        c = (c << 6) | (next & 0x3F);
      }
      if (!valid || c > 0x10FFFF)
        c = 0xFFFD;
      i += valid ? extra + 1 : 1;
    }
    else
    {
      ++i;
    }
    if (c >= 0x10000)
    {
      c -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
    }
    else
    {
      out.push_back(static_cast<char16_t>(c));
    }
  }
  return env->NewString(reinterpret_cast<const jchar*>(out.data()), static_cast<jsize>(out.size()));
}

template <typename Call>
jstring ReadJson(JNIEnv* env, Call call)
{
  for (int attempt = 0; attempt < JSON_ATTEMPTS; ++attempt)
  {
    size_t required = 0;
    romm_result_t result = call(nullptr, 0, &required);
    if (result != ROMM_OK && result != ROMM_ERROR_BUFFER_TOO_SMALL)
      return nullptr;

    std::string buffer(required, '\0');
    result = call(buffer.data(), buffer.size(), &required);
    if (result == ROMM_OK)
    {
      buffer.resize(std::strlen(buffer.c_str()));
      return ToJString(env, buffer);
    }
    if (result != ROMM_ERROR_BUFFER_TOO_SMALL)
      return nullptr;
  }
  return nullptr;
}

jintArray IntPair(JNIEnv* env, jint first, jint second)
{
  const jint values[] = {first, second};
  jintArray array = env->NewIntArray(2);
  env->SetIntArrayRegion(array, 0, 2, values);
  return array;
}

romm_engine_t* Engine()
{
  return RomM::GetEngine();
}
}  // namespace

extern "C" {

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_initialize(
    JNIEnv* env, jclass, jstring state_dir, jstring platforms_json)
{
  std::lock_guard lock(s_engine_mutex);
  if (RomM::GetEngine())
    return ROMM_OK;

  const std::string directory = FromJString(env, state_dir);
  const std::string platforms = FromJString(env, platforms_json);
  romm_engine_t* engine = nullptr;
  const romm_result_t result = romm_engine_create(directory.c_str(), platforms.c_str(), &engine);
  if (result != ROMM_OK)
    return result;

  RomM::InstallEngine(engine);
  return ROMM_OK;
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_setCaBundle(JNIEnv* env,
                                                                                  jclass, jstring pem)
{
  const std::string bundle = FromJString(env, pem);
  return romm_android_set_ca_bundle(bundle.data(), bundle.size());
}

JNIEXPORT jintArray JNICALL
Java_io_github_theprismsystem_romm_RomMNative_probeProtocol(JNIEnv* env, jclass, jstring server)
{
  romm_protocol_status_t status = ROMM_PROTOCOL_UNAVAILABLE;
  const romm_result_t result = romm_engine_probe_protocol(FromJString(env, server).c_str(), &status);
  return IntPair(env, result, status);
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_configureSession(
    JNIEnv* env, jclass, jstring server, jstring username, jstring password, jboolean allow_http)
{
  romm_engine_t* const engine = Engine();
  if (!engine)
    return NO_ENGINE;
  return romm_engine_configure_session(engine, FromJString(env, server).c_str(),
                                       FromJString(env, username).c_str(),
                                       FromJString(env, password).c_str(), allow_http ? 1 : 0);
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_forgetConnection(JNIEnv*, jclass)
{
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_forget_connection(engine) : NO_ENGINE;
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_connect(JNIEnv*, jclass,
                                                                              jboolean synchronize)
{
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_connect(engine, synchronize ? 1 : 0) : NO_ENGINE;
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_disconnect(JNIEnv*, jclass)
{
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_disconnect(engine) : NO_ENGINE;
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_prefetchFile(JNIEnv*, jclass,
                                                                                   jlong file_id)
{
  RomM::SetPlayedFile(static_cast<std::uint64_t>(file_id));
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_prefetch_file(engine, static_cast<romm_file_id_t>(file_id)) :
                  NO_ENGINE;
}

JNIEXPORT jlongArray JNICALL Java_io_github_theprismsystem_romm_RomMNative_launchProgress(JNIEnv* env,
                                                                                            jclass)
{
  if (!Engine())
    return nullptr;
  const RomM::LaunchProgress progress = RomM::LaunchNow();
  const std::array<jlong, 5> values{
      progress.state.loading,
      std::chrono::duration_cast<std::chrono::milliseconds>(progress.state.waited).count(),
      static_cast<jlong>(progress.state.loaded_bytes),
      static_cast<jlong>(progress.bytes_per_second),
      static_cast<jlong>(progress.wait),
  };
  const jlongArray result = env->NewLongArray(static_cast<jsize>(values.size()));
  if (result)
    env->SetLongArrayRegion(result, 0, static_cast<jsize>(values.size()), values.data());
  return result;
}

JNIEXPORT jlong JNICALL Java_io_github_theprismsystem_romm_RomMNative_openFile(JNIEnv* env, jclass,
                                                                               jstring path)
{
  return reinterpret_cast<jlong>(RomM::OpenFile::Open(FromJString(env, path)).release());
}

JNIEXPORT jlong JNICALL Java_io_github_theprismsystem_romm_RomMNative_fileSize(JNIEnv*, jclass,
                                                                               jlong handle)
{
  return static_cast<jlong>(reinterpret_cast<RomM::OpenFile*>(handle)->Size());
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_readFile(
    JNIEnv* env, jclass, jlong handle, jlong offset, jint size, jbyteArray data)
{
  jbyte* bytes = env->GetByteArrayElements(data, nullptr);
  if (!bytes)
    return 0;
  const jint wanted = std::min(size, env->GetArrayLength(data));
  const std::size_t read = reinterpret_cast<RomM::OpenFile*>(handle)->Read(
      static_cast<std::uint64_t>(offset), reinterpret_cast<std::uint8_t*>(bytes),
      static_cast<std::size_t>(wanted));
  env->ReleaseByteArrayElements(data, bytes, 0);
  return static_cast<jint>(read);
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_closeFile(JNIEnv*, jclass,
                                                                               jlong handle)
{
  delete reinterpret_cast<RomM::OpenFile*>(handle);
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_frameShown(JNIEnv*, jclass)
{
  RomM::FrameShown();
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_quitGame(JNIEnv*, jclass)
{
  RomM::QuitGame();
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_endGame(JNIEnv*, jclass)
{
  RomM::EndGame();
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_startTrace(JNIEnv* env, jclass,
                                                                                 jstring path)
{
  return Engine() ? RomM::StartTrace(FromJString(env, path)) : NO_ENGINE;
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_stopTrace(JNIEnv*, jclass)
{
  RomM::StopTrace();
}

JNIEXPORT jintArray JNICALL Java_io_github_theprismsystem_romm_RomMNative_refreshCatalog(
    JNIEnv* env, jclass, jboolean reuse_staged)
{
  romm_engine_t* const engine = Engine();
  int published = 0;
  const romm_result_t result =
      engine ? romm_engine_refresh_catalog(engine, reuse_staged ? 1 : 0, &published) : NO_ENGINE;
  return IntPair(env, result, published);
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_listFiles(JNIEnv* env, jclass)
{
  romm_engine_t* const engine = Engine();
  if (!engine)
    return nullptr;
  return ReadJson(env, [engine](char* buffer, size_t capacity, size_t* required) {
    return romm_engine_list_files(engine, buffer, capacity, required);
  });
}

JNIEXPORT void JNICALL Java_io_github_theprismsystem_romm_RomMNative_setKnownFiles(
    JNIEnv* env, jclass, jobjectArray paths, jlongArray sizes)
{
  const jsize count = env->GetArrayLength(paths);
  if (env->GetArrayLength(sizes) != count)
    return;

  std::unordered_map<std::uint64_t, RomM::KnownFile> known;
  known.reserve(count);
  jlong* const size_values = env->GetLongArrayElements(sizes, nullptr);
  for (jsize i = 0; i < count; ++i)
  {
    auto path = static_cast<jstring>(env->GetObjectArrayElement(paths, i));
    std::string value = FromJString(env, path);
    env->DeleteLocalRef(path);
    if (const std::optional<std::uint64_t> id = RomM::ParseFileId(value))
      known.emplace(*id, RomM::KnownFile{std::move(value), static_cast<std::uint64_t>(size_values[i])});
  }
  env->ReleaseLongArrayElements(sizes, size_values, JNI_ABORT);

  RomM::SetKnownFiles(std::move(known));
}

JNIEXPORT jlongArray JNICALL
Java_io_github_theprismsystem_romm_RomMNative_takeOpenedFileIds(JNIEnv* env, jclass)
{
  const std::vector<std::uint64_t> ids = RomM::TakeOpenedFileIds();
  const std::vector<jlong> values(ids.begin(), ids.end());
  jlongArray result = env->NewLongArray(static_cast<jsize>(values.size()));
  env->SetLongArrayRegion(result, 0, static_cast<jsize>(values.size()), values.data());
  return result;
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_getSettings(JNIEnv* env, jclass)
{
  romm_engine_t* const engine = Engine();
  if (!engine)
    return nullptr;
  return ReadJson(env, [engine](char* buffer, size_t capacity, size_t* required) {
    return romm_engine_get_settings(engine, buffer, capacity, required);
  });
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_setSettings(JNIEnv* env, jclass,
                                                                                  jstring json)
{
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_set_settings(engine, FromJString(env, json).c_str()) : NO_ENGINE;
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_stats(JNIEnv* env, jclass)
{
  romm_engine_t* const engine = Engine();
  if (!engine)
    return nullptr;
  return ReadJson(env, [engine](char* buffer, size_t capacity, size_t* required) {
    return romm_engine_stats(engine, buffer, capacity, required);
  });
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_resultString(JNIEnv* env,
                                                                                      jclass, jint result)
{
  return ToJString(env, romm_result_string(result));
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_version(JNIEnv* env, jclass)
{
  return ToJString(env, romm_version_string());
}

JNIEXPORT jint JNICALL Java_io_github_theprismsystem_romm_RomMNative_clearStorageCache(JNIEnv*, jclass)
{
  romm_engine_t* const engine = Engine();
  return engine ? romm_engine_clear_disk_cache(engine) : NO_ENGINE;
}

JNIEXPORT jstring JNICALL Java_io_github_theprismsystem_romm_RomMNative_streamingPanel(JNIEnv* env,
                                                                                        jclass)
{
  const std::vector<RomM::Line> lines = RomM::PanelLines();
  return lines.empty() ? nullptr : ToJString(env, RomM::JoinLines(lines));
}
}
