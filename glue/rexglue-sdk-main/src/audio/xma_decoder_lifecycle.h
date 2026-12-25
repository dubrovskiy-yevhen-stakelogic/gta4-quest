#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
}

namespace rex::audio {

// Byte image of an xmaframes codec's private data taken right after
// avcodec_open2, before the first packet. Stored sparsely (the ~450 KB
// WMAProDecodeCtx is mostly zero after av_mallocz + decode_init); Restore
// rewrites every byte, so the private data is byte-identical to the post-open
// image of the same AVCodecContext. Valid only for `owner`: the image holds
// pointers into that context (avctx, fdsp, MDCT tables, PutBitContext into its
// own frame_data). PrepareXmaDecoderForStream re-captures or clears it whenever
// it replaces the context, so a stale owner pointer can never match.
struct XmaDecoderSnapshot {
  static constexpr size_t kChunk = 64;
  const AVCodecContext* owner = nullptr;
  size_t size = 0;
  std::vector<uint32_t> chunks;  // offsets of chunks holding a non-zero byte
  std::vector<uint8_t> bytes;    // those chunks, in order

  void Clear() {
    owner = nullptr;
    size = 0;
    chunks.clear();
    bytes.clear();
  }
  bool Capture(const AVCodecContext* context, int priv_size) {
    Clear();
    if (!context || !context->priv_data || priv_size <= 0) return false;
    static const uint8_t kZero[kChunk] = {};
    const auto* priv = static_cast<const uint8_t*>(context->priv_data);
    const size_t total = size_t(priv_size);
    for (size_t offset = 0; offset < total; offset += kChunk) {
      const size_t count = std::min(kChunk, total - offset);
      // memcmp against zeros: same test as a per-byte scan, vectorized.
      if (std::memcmp(priv + offset, kZero, count) != 0) {
        chunks.push_back(uint32_t(offset));
        bytes.insert(bytes.end(), priv + offset, priv + offset + count);
      }
    }
    owner = context;
    size = total;
    return true;
  }
  void Restore(AVCodecContext* context) const {
    auto* priv = static_cast<uint8_t*>(context->priv_data);
    std::memset(priv, 0, size);
    const uint8_t* source = bytes.data();
    for (const uint32_t offset : chunks) {
      const size_t count = std::min(kChunk, size - offset);
      std::memcpy(priv + offset, source, count);
      source += count;
    }
  }
};

// Called under the owning XmaContext lock, never from the CoreAudio callback.
// The bundled raw-frame XMA codec has no complete flush callback. An explicit
// guest context clear/release therefore requires a fresh codec, even when the
// next voice uses the same format (unless gta4_quest_xma_reuse_decoder restores
// the post-open image, see below). Buffer refills, pause/resume and loop wraps
// are stream continuations and must not set reset_pending.
//
// Returns 1 for a new decoder, 0 for continuation, 2 for a reused decoder
// (only with snapshot and reuse), or a negative FFmpeg error.
// A failed replacement keeps reset_pending set: the old stream cannot be used
// as a fallback. Construct before replacing so partial init cannot leak state.
//
// T6 XMA, gta4_quest_xma_reuse_decoder: with reuse (and a snapshot captured when the
// current codec was opened with reuse on), a stream reset with unchanged sample rate and
// channel count returns the open codec to its exact post-open state instead of opening a
// new one (the open rebuilds 7 VLC tables and 8 MDCTs up to 8192 points, allocates and
// zeroes ~450 KB, ~25 % of the XMA thread). Equivalence with a fresh open (FFmpeg 4.4,
// xmaframes):
//  - codec private data (all of WMAProDecodeCtx): restored byte for byte from
//    the post-open image. Its pointers lead to data that decoding never writes
//    (fdsp function table; MDCT revtab/tcos/tsin: imdct_half C/NEON and
//    fft_calc only read them, tmp_buf is used by fft_permute only, which
//    wmaprodec never calls; static VLC/sine tables) or into the private data
//    itself; a fresh open recomputes the same values deterministically.
//  - generic decode state in AVCodecInternal: avcodec_flush_buffers clears the
//    buffered packet/frame, ds.in_pkt partial packet, packet props, draining
//    flags and the null bsf; xmaframes has no .flush callback, so the codec is
//    not touched. skip_samples stays 0 (our packets carry no side data), the
//    frame pool only supplies buffers the decoder fully overwrites.
//  - AVCodecContext fields written while decoding: frame_number and the
//    pts_correction counters (timestamps only) are reset to their open values
//    below. decode_init's own writes (block_align, sample_fmt, channel_layout)
//    and sample_rate/channels are never changed by decoding.
inline int PrepareXmaDecoderForStream(AVCodec* codec, AVCodecContext*& current,
                                     AVFrame* frame, bool& reset_pending,
                                     int sample_rate, int channels,
                                     XmaDecoderSnapshot* snapshot = nullptr,
                                     bool reuse = false) {
  if (!codec || !frame || sample_rate <= 0 || channels < 1 || channels > 2) {
    reset_pending = true;
    return AVERROR(EINVAL);
  }
  if (!reset_pending && current && avcodec_is_open(current) &&
      current->sample_rate == sample_rate && current->channels == channels) {
    return 0;
  }

  if (reuse && snapshot && reset_pending && current && avcodec_is_open(current) &&
      current->priv_data && current->codec == codec && snapshot->owner == current &&
      snapshot->size == size_t(codec->priv_data_size) &&
      current->sample_rate == sample_rate && current->channels == channels) {
    avcodec_flush_buffers(current);
    snapshot->Restore(current);
    current->frame_number = 0;
    current->pts_correction_num_faulty_pts = 0;
    current->pts_correction_num_faulty_dts = 0;
    current->pts_correction_last_pts = INT64_MIN;
    current->pts_correction_last_dts = INT64_MIN;
    av_frame_unref(frame);
    reset_pending = false;
    return 2;
  }

  reset_pending = true;
  AVCodecContext* replacement = avcodec_alloc_context3(codec);
  if (!replacement) return AVERROR(ENOMEM);
  replacement->sample_rate = sample_rate;
  replacement->channels = channels;
  const int result = avcodec_open2(replacement, codec, nullptr);
  if (result < 0) {
    avcodec_free_context(&replacement);
    return result;
  }

  av_frame_unref(frame);
  avcodec_free_context(&current);
  current = replacement;
  reset_pending = false;
  // The image must be taken before the first packet; a context opened with
  // reuse off has no image and is simply reopened on its next reset.
  if (snapshot) {
    if (reuse) {
      snapshot->Capture(current, codec->priv_data_size);
    } else {
      snapshot->Clear();
    }
  }
  return 1;
}

}  // namespace rex::audio
