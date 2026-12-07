/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <cstdlib>
#include <unistd.h>

// Which DTS streams Kodi may pass through to a SoundSend running the M3 DTS image (patch 9109).
//
// The SoundSend's DSP plays a passthrough DTS stream only when its framework's stream key is in the auto-switch table:
// 0x0b (core, IEC type I), 0x411 (DTS-HD MA, type IV) and 0x511 (DTS:X). Any other key is silence, not a fallback
// (dts_review.md 1.5). Kodi sees the FFmpeg profile and the sample rate before it opens the passthrough codec, so it
// can route each stream to what the table serves: pass it as it is, send the core only (STREAM_TYPE_DTSHD_CORE,
// key 0x0b), or decode it to LPCM. The rules are a table (kRules below), first match wins.
// Off while the file /storage/.kodi/userdata/ss_dts_policy_off exists (or env KODI_DTS_POLICY_OFF is set): then
// Kodi's stock choice stands.
// Header-only (included by AudioSinkAE.cpp), so the patch adds no source file to Kodi's CMake lists: a CMake
// re-configure outside the CoreELEC build environment fails, and the incremental build would need one.
class CDtsPassthroughPolicy
{
public:
  // Mirrors FFmpeg's AV_PROFILE_DTS_* (libavcodec/defs.h); the caller static_asserts the values.
  enum Profile
  {
    UNKNOWN = -99,
    DTS = 20,
    DTS_ES = 30,
    DTS_96_24 = 40,
    DTS_HD_HRA = 50,
    DTS_HD_MA = 60,
    DTS_HD_MA_X = 61,
    DTS_HD_MA_X_IMAX = 62,
    DTS_EXPRESS = 70,
  };
  enum Action
  {
    PASS,   // Kodi's own choice (MA / DTS:X as type IV, the core as type I)
    CORE,   // the core only (type I, key 0x0b)
    DECODE, // no passthrough: Kodi decodes to LPCM
  };
  struct Rule
  {
    int profile; // ANY = -1
    int rate;    // the stream's sample rate as the demuxer reports it; 0 = any
    Action action;
    const char* why;
  };
  static constexpr int ANY = -1;

  // First matching rule for this stream; why (if not null) gets the rule's reason. A sample rate of 0 (not known
  // yet: VideoPlayer asks again once it is) always passes. CORE: the core of a 48 kHz-family stream runs at 48 kHz
  // (CoreRate); the 44.1 kHz family never maps to CORE (its core rate puts rate bits in the key).
  static Action Decide(int profile, int sampleRate, const char** why = nullptr);
  static bool Enabled();
  static int CoreRate(int sampleRate) { return sampleRate == 96000 || sampleRate == 192000 ? 48000 : sampleRate; }
  static const Rule* Rules(unsigned int& count);
  static const char* Name(Action a);
};

namespace DtsPassthroughPolicyTable
{
using P = CDtsPassthroughPolicy;

// First match wins. Keys from the stock classifier (stream_key_4036.md, dts_kodi_safety.md): type I core 0x0b; type IV
// 0x411 + flags 0x100 (DTS:X) and the rate bits 0x4000 (88.2 / 96 kHz) / 0xc000 (176.4 / 192 kHz). The table of the
// M3 image serves 0x0b, 0x411 and 0x511 only.
inline const P::Rule kRules[] = {
    {P::DTS_HD_MA, 48000, P::PASS, "DTS-HD MA 48 kHz: key 0x411"},
    {P::DTS_HD_MA_X, 48000, P::PASS, "DTS:X 48 kHz: key 0x511"},
    {P::DTS_HD_MA_X_IMAX, 48000, P::CORE, "IMAX Enhanced: key not known (no sample); core key 0x0b"},
    {P::DTS_HD_MA_X_IMAX, 96000, P::CORE, "IMAX Enhanced 96 kHz: core key 0x0b"},
    {P::DTS_HD_MA, 96000, P::CORE, "DTS-HD MA 96 kHz: key 0x4411 not in the table; core key 0x0b"},
    {P::DTS_HD_MA, 192000, P::CORE, "DTS-HD MA 192 kHz: key 0xc411 not in the table; core key 0x0b"},
    {P::DTS_HD_MA_X, 96000, P::CORE, "DTS:X 96 kHz: not in the table; core key 0x0b"},
    {P::DTS_HD_HRA, 48000, P::CORE, "DTS-HD HRA: Kodi packs it with period 2048 (Pc 0x211), no key; core key 0x0b"},
    {P::DTS_HD_HRA, 96000, P::CORE, "DTS-HD HRA 96 kHz: no key; core key 0x0b"},
    {P::DTS_HD_HRA, 192000, P::CORE, "DTS-HD HRA 192 kHz: no key; core key 0x0b"},
    {P::DTS, 48000, P::PASS, "DTS core 48 kHz: key 0x0b"},
    {P::DTS_ES, 48000, P::PASS, "DTS-ES 48 kHz: core key 0x0b (XCh not decoded)"},
    {P::DTS_96_24, 48000, P::PASS, "DTS 96/24 reported at 48 kHz: core key 0x0b"},
    {P::DTS_96_24, 96000, P::CORE, "DTS 96/24: the 48 kHz core, key 0x0b (X96 not decoded)"},
    {P::UNKNOWN, 48000, P::PASS, "DTS, profile not reported: Kodi sends the core, key 0x0b"},
    {P::ANY, 0, P::DECODE, "anything else (DTS Express / LBR, 44.1 kHz family, MA at 44.1 / 88.2 / 176.4 kHz, "
                           "unknown profiles): no key in the table"},
};
} // namespace DtsPassthroughPolicyTable

inline const CDtsPassthroughPolicy::Rule* CDtsPassthroughPolicy::Rules(unsigned int& count)
{
  count = sizeof(DtsPassthroughPolicyTable::kRules) / sizeof(DtsPassthroughPolicyTable::kRules[0]);
  return DtsPassthroughPolicyTable::kRules;
}

inline const char* CDtsPassthroughPolicy::Name(Action a)
{
  switch (a)
  {
    case PASS: return "pass";
    case CORE: return "core";
    case DECODE: return "decode";
  }
  return "?";
}

inline CDtsPassthroughPolicy::Action CDtsPassthroughPolicy::Decide(int profile, int sampleRate, const char** why)
{
  if (sampleRate <= 0)
  {
    if (why)
      *why = "sample rate not known yet";
    return PASS;
  }
  for (const Rule& r : DtsPassthroughPolicyTable::kRules)
  {
    if (r.profile != ANY && r.profile != profile)
      continue;
    if (r.rate && r.rate != sampleRate)
      continue;
    if (why)
      *why = r.why;
    return r.action;
  }
  if (why)
    *why = "no rule";
  return DECODE;
}

inline bool CDtsPassthroughPolicy::Enabled()
{
  if (std::getenv("KODI_DTS_POLICY_OFF"))
    return false;
  return access("/storage/.kodi/userdata/ss_dts_policy_off", F_OK) != 0;
}
