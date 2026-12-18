#include <romm/romm.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #expr);                           \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

int main(void) {
    if (romm_abi_version() != ROMM_ABI_VERSION)
        return 1;

    if (strcmp(romm_result_string(ROMM_OK), "Success") != 0)
        return 2;

    if (sizeof(romm_file_id_t) != 8)
        return 3;

    if (sizeof(romm_handle_t) != 8)
        return 4;

    printf("Native library version: %s\n", romm_version_string());

    printf("C API ABI version: %u\n", (unsigned)romm_abi_version());

    romm_engine_t* engine = NULL;
    int published = -1;
    size_t required = 0, count = 99;
    romm_handle_t handle = 0;
    CHECK(romm_engine_create(NULL, NULL, &engine) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_create(".", "{}", &engine) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_create(".", "[]", &engine) == ROMM_OK);
    CHECK(engine != NULL);
    CHECK(romm_engine_list_files(engine, NULL, 0, &required) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_list_content(NULL, NULL, 0, &required) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_list_content(engine, NULL, 0, &required) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_stats(engine, NULL, 0, &required) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_open_file(engine, 1, &handle) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_read_at(engine, 1, 0, NULL, 0, &count) == ROMM_ERROR_INVALID_STATE);
    CHECK(count == 0);
    CHECK(romm_engine_close_file(engine, 1) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_prefetch_file(NULL, 1) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_prefetch_file(engine, 1) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_file_stats(NULL, 1, NULL, 0, &required) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_file_stats(engine, 1, NULL, 0, NULL) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_file_stats(engine, 1, NULL, 0, &required) == ROMM_ERROR_INVALID_STATE);
    CHECK(romm_engine_clear_disk_cache(NULL) == ROMM_ERROR_INVALID_ARGUMENT);
    CHECK(romm_engine_refresh_catalog(engine, 0, &published) == ROMM_ERROR_INVALID_STATE);
    CHECK(published == 0);
    CHECK(romm_engine_disconnect(engine) == ROMM_OK);
    romm_engine_destroy(engine);
    romm_engine_destroy(NULL);
    return 0;
}
