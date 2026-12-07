/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class CAEStreamInfo;

// Bank of pre-packed "silence" streams, one file per passthrough format, read at runtime from
// <userdata>/silence/<name>.bin (default /storage/.kodi/userdata/silence/, override with env KODI_SILENCE_DIR).
// A file is a sequence of complete bursts exactly as Kodi's packer buffer holds them (IEC 61937 / MAT, native 16-bit LE);
// its size must be a multiple of the format's burst (BurstBytes).
// Patch 9110 (generalises 9108, which did it for DTS only): every call is ONE WHOLE BURST of the stream's format
// (AC-3 6,144 B, E-AC-3 24,576 B, TrueHD / MAT 61,440 B, DTS 4 x m_dtsPeriod), whatever pause_burst_ms says (SYNC_ADJUST
// asks for 1..GetDuration() ms), and a pause reads the file through one byte cursor (Cursor::offset), so a pause is a
// whole number of bursts, never splices from the middle of a burst, and real data resumes on a burst boundary.
// Names: truehd, truehd-atmos, eac3, eac3-atmos, ac3, dts512, dts1024, dts2048, dtshd-core, dtshd, dtshd-ma, dtshd-ma-x (9107).
// Used by CAEBitstreamPacker::PackPause: when a matching file exists, each call returns the next burst (looped) instead of
// an IEC pause burst / zeros, so downstream decoders stay locked on the format while playback is paused or underrunning.
// CAEBitstreamPacker::Reset (every real packet) ends the pause: EndPause logs one INFO line and rewinds the cursor.
class CSilenceBank
{
public:
  // One pause in progress (one per CAEBitstreamPacker): where it is in its file and what it has sent.
  struct Cursor
  {
    unsigned int offset = 0; // byte offset in the file of the next call (a multiple of the burst)
    unsigned int burst = 0; // burst bytes of the stream's format
    unsigned int calls = 0; // calls served from the bank
    unsigned int misses = 0; // calls the bank could not serve (PackPause fell back to IEC pause bursts / zeros)
    unsigned int askedMs = 0; // sum of the pause_burst_ms asked for by those calls
    unsigned int minMs = 0, maxMs = 0; // smallest / largest pause_burst_ms of the pause
    unsigned long long bytes = 0; // bytes served
    std::string name; // file used (without .bin)
  };

  // Bytes of one whole burst of the stream's format; 0 when the type has no fixed burst (then RequestBytes falls
  // back to GetOutputRate x millis x channels x 2, which the bank only serves if the file happens to fit).
  static unsigned int BurstBytes(const CAEStreamInfo& info);
  // Bytes one PackPause call asks the bank for: BurstBytes, or the millis-derived size for unknown types.
  static unsigned int RequestBytes(const CAEStreamInfo& info, unsigned int millis, unsigned int outputRate,
                                   unsigned int outputChannels);
  // Writes `bytes` bytes of silence into dest, continuing the pause at cur.offset (the file is a ring), and records the
  // call (millis = the pause_burst_ms asked for); false if no usable silence exists for this stream (counted as a miss).
  static bool Fill(const CAEStreamInfo& info, unsigned int bytes, unsigned int millis, Cursor& cur, uint8_t* dest);
  // Ends the pause (if one ran): one INFO line, then rewinds the cursor so the next pause starts at the head of its file:
  //   CSilenceBank: pause end (real data): file=truehd-atmos calls=5 asked_ms=1-20 total_ms=24 bytes=307200
  //   bursts=5x61440 boundary=yes misses=0
  // boundary=yes: the pause ended on a burst boundary; NO: it did not (the F1 fault); fallback: no bank silence at all.
  static void EndPause(Cursor& cur, const char* why);
};
