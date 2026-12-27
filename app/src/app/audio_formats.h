/* Navi5 — the containers and codecs the player opens. Everything else is refused.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace app {

// FFmpeg demuxer names: MP3, FLAC, raw AAC, Ogg, MP4/M4A, WAV, AIFF, WavPack,
// WMA, and Matroska audio (MKA, WebM).
constexpr const char *audio_containers = "mp3,flac,aac,ogg,mov,wav,aiff,wv,asf,matroska";
// FFmpeg decoder names probing may open: the codecs below and cover pictures, so
// a file with video or anything else in it never reaches another decoder.
constexpr const char *probe_decoders =
    "mp3float,mp3,flac,aac,opus,libopus,alac,vorbis,libvorbis,wavpack,wmav1,wmav2,"
    "pcm_u8,pcm_s8,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,"
    "pcm_f32le,pcm_f32be,pcm_f64le,pcm_f64be,mjpeg,png,gif,bmp,webp";
// Largest single FFmpeg allocation; lengths come from the file, so they can lie.
constexpr size_t max_allocation = 128u << 20;

inline bool supported_codec(AVCodecID id)
{
    switch (id) {
    case AV_CODEC_ID_MP3: case AV_CODEC_ID_FLAC: case AV_CODEC_ID_AAC: case AV_CODEC_ID_OPUS:
    case AV_CODEC_ID_ALAC: case AV_CODEC_ID_VORBIS: case AV_CODEC_ID_WAVPACK:
    case AV_CODEC_ID_WMAV1: case AV_CODEC_ID_WMAV2:
    // WAV and AIFF: 8 to 32-bit integer, 32 and 64-bit float.
    case AV_CODEC_ID_PCM_U8: case AV_CODEC_ID_PCM_S8:
    case AV_CODEC_ID_PCM_S16LE: case AV_CODEC_ID_PCM_S16BE:
    case AV_CODEC_ID_PCM_S24LE: case AV_CODEC_ID_PCM_S24BE:
    case AV_CODEC_ID_PCM_S32LE: case AV_CODEC_ID_PCM_S32BE:
    case AV_CODEC_ID_PCM_F32LE: case AV_CODEC_ID_PCM_F32BE:
    case AV_CODEC_ID_PCM_F64LE: case AV_CODEC_ID_PCM_F64BE: return true;
    default: return false;
    }
}

} // namespace app
