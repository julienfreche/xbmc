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
// read in calls of RequestBytes() each (the file size must be a multiple of it). AC-3 / E-AC-3 / TrueHD: one pause of
// pause_burst_ms (GetOutputRate x ms x channels x 2 bytes). DTS (patch 9108): always one whole burst (4 x m_dtsPeriod
// bytes), whatever pause_burst_ms says (Kodi truncates 10.67 ms to 10), so a pause ends on a burst boundary.
// Names: truehd, truehd-atmos, eac3, eac3-atmos, ac3, dts512, dts1024, dts2048, dtshd-core, dtshd, dtshd-ma, dtshd-ma-x (9107).
// Used by CAEBitstreamPacker::PackPause: when a matching file exists, each call returns the next burst (looped) instead of
// an IEC pause burst / zeros, so downstream decoders stay locked on the format while playback is paused or underrunning.
class CSilenceBank
{
public:
  // Bytes one PackPause call asks the bank for (see above).
  static unsigned int RequestBytes(const CAEStreamInfo& info, unsigned int millis, unsigned int outputRate,
                                   unsigned int outputChannels);
  // Writes one burst (burstBytes) into dest and advances idx; false if no usable silence exists for this stream.
  static bool Fill(const CAEStreamInfo& info, unsigned int burstBytes, unsigned int& idx, uint8_t* dest);
};
