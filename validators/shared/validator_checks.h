#pragma once
#include <romm/romm.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strings are UTF-8 and valid only for the duration of the callback.
 * A nonzero return means validation failed. Callbacks run on the calling thread.
 * The caller must serialize lifecycle operations and keep the engine connected. */
typedef void (*validator_report_fn)(void* context, const char* test,
                                   const char* status, const char* detail);
int validator_check_catalog(romm_engine_t* engine, validator_report_fn report, void* context);
int validator_check_file(romm_engine_t* engine, romm_file_id_t file,
                         validator_report_fn report, void* context);

#ifdef __cplusplus
}
#endif
