/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "SilenceBank.h"

#include "AEStreamInfo.h"
#include "utils/log.h"

#include <cstdio>
#include <cstdlib>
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

unsigned int CSilenceBank::RequestBytes(const CAEStreamInfo& info, unsigned int millis, unsigned int outputRate,
                                        unsigned int outputChannels)
{
  switch (info.m_type)
  {
    // DTS: one whole burst per call. GetDuration() is 512 / 48000 s = 10.67 ms, but ActiveAE hands it over as an int
    // (pause_burst_ms = 10), so a request of 10 ms of output (30,720 of 32,768 bytes for MA, 1,920 of 2,048 for the core)
    // left the stream mid-burst at the end of 15 pauses in 16 and the first real burst followed a truncated one
    // (dts_review.md 1.3; the SoundSend's M3 / M2 then drops two frames). SYNC_ADJUST's shorter requests get a whole
    // burst as well (<= 10.67 ms of silence instead of the error); ActiveAE measures the sink delay and corrects the rest.
    case CAEStreamInfo::STREAM_TYPE_DTS_512:
    case CAEStreamInfo::STREAM_TYPE_DTS_1024:
    case CAEStreamInfo::STREAM_TYPE_DTS_2048:
    case CAEStreamInfo::STREAM_TYPE_DTSHD_CORE:
    case CAEStreamInfo::STREAM_TYPE_DTSHD:
    case CAEStreamInfo::STREAM_TYPE_DTSHD_MA:
      if (info.m_dtsPeriod > 0)
        return info.m_dtsPeriod * 4;
      break;
    default:
      break;
  }
  return static_cast<unsigned int>(outputRate * millis / 1000.0 * outputChannels * 2 + 0.5);
}

bool CSilenceBank::Fill(const CAEStreamInfo& info, unsigned int burstBytes, unsigned int& idx, uint8_t* dest)
{
  const char* base = NameFor(info.m_type);
  if (!base)
    return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  // Atmos streams: prefer <name>-atmos so the downstream decoder stays in (or lands in) its Atmos mode
  const std::vector<uint8_t>* found = nullptr;
  if (info.m_atmos)
    found = &Load(std::string(base) + "-atmos", burstBytes);
  // DTS:X: prefer <name>-x (silence cut from a DTS:X track): the SoundSend's framework keys DTS:X (0x511) apart from
  // MA (0x411) and reloads its decoder set on every key change, at pause and again at resume
  else if (info.m_dtsx && info.m_type == CAEStreamInfo::STREAM_TYPE_DTSHD_MA)
    found = &Load(std::string(base) + "-x", burstBytes);
  if (!found || found->empty())
    found = &Load(base, burstBytes);
  const std::vector<uint8_t>& d = *found;
  if (d.empty())
    return false;
  const unsigned int count = d.size() / burstBytes;
  std::memcpy(dest, d.data() + static_cast<size_t>(idx % count) * burstBytes, burstBytes);
  idx = (idx + 1) % count;
  return true;
}
