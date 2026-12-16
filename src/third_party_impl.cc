// Dedicated translation unit for third-party single-header implementations (warning-isolated cleanly).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#define DR_MP3_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_WAV_IMPLEMENTATION
#include "dr_mp3.h"
#include "dr_flac.h"
#include "dr_wav.h"

// Use miniaudio purely as our WASAPI output backend + sample-rate converter + lock-free ring buffer.
// We disable built-in miniaudio codecs because dr_libs + stb_vorbis + MediaFoundation provide full control.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
