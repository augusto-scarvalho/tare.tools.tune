/* Stateful stereo streams. Use one owner per handle, serializing all calls.
 * Configure between blocks (JSON parsing may allocate). Rendering overwrites
 * 2 * n_frames floats without allocating. Reset rewinds with current settings.
 * Rates: 16000..192000 Hz. Constructors return NULL on failure. Status codes:
 * 0 success, 1 invalid argument/settings, 2 out of memory. */
#ifndef TARE_STREAM_H
#define TARE_STREAM_H

#include <stdint.h>

#ifndef TT_API
#if defined(TARE_TUNE_STATIC)
#define TT_API
#elif defined(_WIN32) && defined(TARE_TUNE_BUILD)
#define TT_API __declspec(dllexport)
#elif defined(_WIN32)
#define TT_API __declspec(dllimport)
#elif defined(__GNUC__)
#define TT_API __attribute__((visibility("default")))
#else
#define TT_API
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tt_ambient tt_ambient;
TT_API tt_ambient *tt_ambient_new(uint64_t seed, int32_t sample_rate);
TT_API void tt_ambient_free(tt_ambient *a);
TT_API void tt_ambient_reset(tt_ambient *a, uint64_t seed);
/* Partial object of normalized levels. Defaults to silence with master_gain 0.7. */
TT_API int32_t tt_ambient_set_params(tt_ambient *a, const char *params_json);
TT_API int32_t tt_ambient_render_block(tt_ambient *a, float *interleaved_stereo, int32_t n_frames);

typedef struct tt_bard tt_bard;
TT_API tt_bard *tt_bard_new(uint64_t seed, int32_t sample_rate);
TT_API void tt_bard_free(tt_bard *b);
TT_API void tt_bard_reset(tt_bard *b, uint64_t seed);
/* Partial object: playing, mood, tempo_bpm (0 for default), vocalize, volume, seed. */
TT_API int32_t tt_bard_configure(tt_bard *b, const char *params_json);
TT_API int32_t tt_bard_render_block(tt_bard *b, float *interleaved_stereo, int32_t n_frames);

#ifdef __cplusplus
}
#endif
#endif
