/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <cstddef>
#include <cstdint>

class CAEStreamInfo;

// Bank of pre-packed "silence" streams, one file per passthrough format, read at runtime from
// <userdata>/silence/<name>.bin (default /storage/.kodi/userdata/silence/, override with env KODI_SILENCE_DIR).
// A file is a sequence of complete bursts exactly as Kodi's packer buffer holds them (IEC 61937 / MAT, native 16-bit LE),
// each burst being the size of one pause burst for that stream (duration GetDuration(), output rate and channels).
// Names: truehd, truehd-atmos, eac3, eac3-atmos, ac3, dts512, dts1024, dts2048, dtshd-core, dtshd, dtshd-ma.
// Used by CAEBitstreamPacker::PackPause: when a matching file exists, each call returns the next burst (looped) instead of
// an IEC pause burst / zeros, so downstream decoders stay locked on the format while playback is paused or underrunning.
class CSilenceBank
{
public:
  // Writes one burst (burstBytes) into dest and advances idx; false if no usable silence exists for this stream.
  static bool Fill(const CAEStreamInfo& info, unsigned int burstBytes, unsigned int& idx, uint8_t* dest);
};
