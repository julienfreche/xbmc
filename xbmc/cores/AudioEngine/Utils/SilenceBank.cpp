/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "SilenceBank.h"

#include "AEStreamInfo.h"
#include "utils/log.h"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace
{
std::mutex g_mutex;
std::map<std::string, std::vector<uint8_t>> g_cache; // empty vector = looked up, not usable

const char* NameFor(CAEStreamInfo::DataType t)
{
  switch (t)
  {
    case CAEStreamInfo::STREAM_TYPE_TRUEHD: return "truehd";
    case CAEStreamInfo::STREAM_TYPE_EAC3: return "eac3";
    case CAEStreamInfo::STREAM_TYPE_AC3: return "ac3";
    case CAEStreamInfo::STREAM_TYPE_DTS_512: return "dts512";
    case CAEStreamInfo::STREAM_TYPE_DTS_1024: return "dts1024";
    case CAEStreamInfo::STREAM_TYPE_DTS_2048: return "dts2048";
    case CAEStreamInfo::STREAM_TYPE_DTSHD_CORE: return "dtshd-core";
    case CAEStreamInfo::STREAM_TYPE_DTSHD: return "dtshd";
    case CAEStreamInfo::STREAM_TYPE_DTSHD_MA: return "dtshd-ma";
    default: return nullptr;
  }
}

const std::vector<uint8_t>& Load(const std::string& name, unsigned int burstBytes)
{
  const std::string key = name + ":" + std::to_string(burstBytes);
  auto it = g_cache.find(key);
  if (it != g_cache.end())
    return it->second;

  std::vector<uint8_t>& data = g_cache[key];
  const char* dir = std::getenv("KODI_SILENCE_DIR");
  const std::string path = std::string(dir ? dir : "/storage/.kodi/userdata/silence") + "/" + name + ".bin";
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f)
    return data;
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (size > 0 && burstBytes > 0 && static_cast<unsigned long>(size) % burstBytes == 0)
  {
    data.resize(size);
    if (std::fread(data.data(), 1, size, f) != static_cast<size_t>(size))
      data.clear();
    else
      CLog::Log(LOGINFO, "CSilenceBank: loaded {} ({} bursts of {} bytes)", path, size / burstBytes, burstBytes);
  }
  else
    CLog::Log(LOGWARNING, "CSilenceBank: {} ignored: size {} is not a multiple of the burst size {}", path, size,
              burstBytes);
  std::fclose(f);
  return data;
}
} // namespace

unsigned int CSilenceBank::BurstBytes(const CAEStreamInfo& info)
{
  switch (info.m_type)
  {
    // One IEC 61937 burst as Kodi's packer emits it: AC-3 1,536 frames of 2 x 16 bit; E-AC-3 6,144 frames at 4 x the rate;
    // TrueHD one MAT frame (24 access units, 3,840 frames of 8 x 16 bit at 192 / 176.4 kHz). The durations are whole
    // milliseconds at 48 kHz (32, 32, 20 ms), but ActiveAE's SYNC_ADJUST asks for min(error, GetDuration()) ms, so the
    // old millis-derived request cut bursts: the captures show 3,072-byte (1 ms) TrueHD and 23,040-byte (30 ms) E-AC-3
    // calls, and AC-3 at 44.1 kHz is 34.8 ms (holistic_review.md F1).
    case CAEStreamInfo::STREAM_TYPE_AC3:
      return 6144;
    case CAEStreamInfo::STREAM_TYPE_EAC3:
      return 24576;
    case CAEStreamInfo::STREAM_TYPE_TRUEHD:
      return 61440;
    // DTS (9108): GetDuration() is 512 / 48000 s = 10.67 ms, handed over as an int (10 ms): 30,720 of 32,768 bytes for
    // MA, 1,920 of 2,048 for the core (dts_review.md 1.3).
    case CAEStreamInfo::STREAM_TYPE_DTS_512:
    case CAEStreamInfo::STREAM_TYPE_DTS_1024:
    case CAEStreamInfo::STREAM_TYPE_DTS_2048:
    case CAEStreamInfo::STREAM_TYPE_DTSHD_CORE:
    case CAEStreamInfo::STREAM_TYPE_DTSHD:
    case CAEStreamInfo::STREAM_TYPE_DTSHD_MA:
      return info.m_dtsPeriod * 4;
    default:
      return 0;
  }
}

unsigned int CSilenceBank::RequestBytes(const CAEStreamInfo& info, unsigned int millis, unsigned int outputRate,
                                        unsigned int outputChannels)
{
  // One whole burst per call, whatever millis says: a SYNC_ADJUST call then plays up to one burst of silence (<= 32 ms)
  // instead of the error it asked for; ActiveAE measures the sink delay and corrects the rest, as for DTS since 9108.
  const unsigned int burst = BurstBytes(info);
  if (burst > 0)
    return burst;
  return static_cast<unsigned int>(outputRate * millis / 1000.0 * outputChannels * 2 + 0.5);
}

bool CSilenceBank::Fill(const CAEStreamInfo& info, unsigned int bytes, unsigned int millis, Cursor& cur, uint8_t* dest)
{
  if (cur.calls == 0 && cur.misses == 0)
  {
    cur.minMs = cur.maxMs = millis;
    cur.burst = BurstBytes(info);
  }
  cur.minMs = millis < cur.minMs ? millis : cur.minMs;
  cur.maxMs = millis > cur.maxMs ? millis : cur.maxMs;
  const char* base = NameFor(info.m_type);
  if (!base || bytes == 0)
  {
    cur.misses++;
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  // Atmos streams: prefer <name>-atmos so the downstream decoder stays in (or lands in) its Atmos mode
  std::string name;
  const std::vector<uint8_t>* found = nullptr;
  if (info.m_atmos)
    found = &Load(name = std::string(base) + "-atmos", bytes);
  // DTS:X: prefer <name>-x (silence cut from a DTS:X track): the SoundSend's framework keys DTS:X (0x511) apart from
  // MA (0x411) and reloads its decoder set on every key change, at pause and again at resume
  else if (info.m_dtsx && info.m_type == CAEStreamInfo::STREAM_TYPE_DTSHD_MA)
    found = &Load(name = std::string(base) + "-x", bytes);
  if (!found || found->empty())
    found = &Load(name = base, bytes);
  const std::vector<uint8_t>& d = *found;
  if (d.empty())
  {
    if (cur.name.empty())
      cur.name = base;
    cur.misses++;
    return false;
  }
  // One byte cursor per pause, whatever the call sizes (9110): the old index counted calls of the current size, so a
  // pause that mixed sizes (61,440 then 3,072 bytes) used one size's call number as the other's and copied from the
  // middle of a burst. The file is a ring; the cursor only ever moves by `bytes`.
  if (cur.name != name)
  {
    cur.name = name;
    cur.offset = 0;
  }
  const size_t size = d.size();
  size_t pos = cur.offset % size;
  for (unsigned int done = 0; done < bytes;)
  {
    const size_t n = std::min<size_t>(bytes - done, size - pos);
    std::memcpy(dest + done, d.data() + pos, n);
    done += n;
    pos = (pos + n) % size;
  }
  cur.offset = static_cast<unsigned int>(pos);
  cur.calls++;
  cur.askedMs += millis;
  cur.bytes += bytes;
  return true;
}

void CSilenceBank::EndPause(Cursor& cur, const char* why)
{
  if (cur.calls > 0 || cur.misses > 0)
  {
    // The pause started on a burst boundary (after a whole real burst); it ended on one when its bytes are a whole
    // number of bursts. A "NOT on a burst boundary" line is the junction fault of holistic_review.md F1.
    const bool whole = cur.burst > 0 && cur.bytes % cur.burst == 0;
    CLog::Log(LOGINFO,
              "CSilenceBank: pause end ({}): file={} calls={} asked_ms={}-{} total_ms={} bytes={} bursts={}x{} "
              "boundary={} misses={}",
              why, cur.name.empty() ? "none" : cur.name, cur.calls, cur.minMs, cur.maxMs, cur.askedMs, cur.bytes,
              cur.burst ? cur.bytes / cur.burst : 0, cur.burst,
              cur.calls == 0 ? "fallback" : whole ? "yes" : "NO", cur.misses);
  }
  cur = Cursor();
}
