// Compiled once for the audio runtime. The upstream decoder is included here
// so its declarations stay out of the C++ build.
#include "stb_vorbis.c"

#include "stb_vorbis_amr.h"

AmrVorbis* amr_vorbis_open(const char* path, int* channels, int* rate, int* error) {
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_filename(path, &err, NULL);
    if (!v) {
        if (error) *error = err;
        return NULL;
    }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    if (channels) *channels = info.channels;
    if (rate) *rate = (int)info.sample_rate;
    if (error) *error = 0;
    return (AmrVorbis*)v;
}

int amr_vorbis_read(AmrVorbis* v, float* out, int frames) {
    if (!v || !out || frames <= 0) return 0;
    stb_vorbis* s = (stb_vorbis*)v;
    stb_vorbis_info info = stb_vorbis_get_info(s);
    return stb_vorbis_get_samples_float_interleaved(s, info.channels, out,
                                                    frames * info.channels);
}

int amr_vorbis_seek_start(AmrVorbis* v) {
    return v ? stb_vorbis_seek_start((stb_vorbis*)v) : 0;
}

void amr_vorbis_close(AmrVorbis* v) {
    if (v) stb_vorbis_close((stb_vorbis*)v);
}
