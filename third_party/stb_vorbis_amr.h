// C interface to the vendored stb_vorbis decoder, for the audio runtime.
// stb_vorbis.c is upstream v1.24 (public domain); this wrapper only hides the
// large declaration section from the C++ side.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef void AmrVorbis;

// Opens an Ogg Vorbis file. Returns null on failure; *channels and *rate come
// from the stream info. `error` holds stb_vorbis's error code.
AmrVorbis* amr_vorbis_open(const char* path, int* channels, int* rate, int* error);
// Reads up to `frames` sample frames as interleaved float; returns the frame
// count read (0 at end of stream).
int amr_vorbis_read(AmrVorbis* v, float* out, int frames);
int amr_vorbis_seek_start(AmrVorbis* v);
void amr_vorbis_close(AmrVorbis* v);

#ifdef __cplusplus
}
#endif
