/*
 *  Copyright (C) 2010-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#define AC3_ENCODE_BITRATE 640000
#define EAC3_ENCODE_BITRATE 768000
#define DTS_ENCODE_BITRATE 1411200

#include "cores/AudioEngine/Encoders/AEEncoderFFmpeg.h"

#include "cores/AudioEngine/Utils/AEUtil.h"
#include "cores/FFmpeg.h"
#include "utils/log.h"

extern "C"
{
#include <libavutil/channel_layout.h>
}

#include <cassert>
#include <cmath>
#include <string.h>

using FFMPEG_HELP_TOOLS::FFMpegErrorToString;
using FFMPEG_HELP_TOOLS::FFMpegException;

CAEEncoderFFmpeg::CAEEncoderFFmpeg() : m_CodecCtx(nullptr)
{
}

CAEEncoderFFmpeg::~CAEEncoderFFmpeg()
{
  Reset();
  avcodec_free_context(&m_CodecCtx);
}

bool CAEEncoderFFmpeg::IsCompatible(const AEAudioFormat& format)
{
  if (!m_CodecCtx)
    return false;

  bool match = (
    format.m_dataFormat == m_CurrentFormat.m_dataFormat &&
    format.m_sampleRate == m_CurrentFormat.m_sampleRate
  );

  if (match)
  {
    CAEChannelInfo layout;
    BuildChannelLayout(AV_CH_LAYOUT_5POINT1_BACK, layout); /* hard coded for AC3 & DTS currently */
    match = (m_CurrentFormat.m_channelLayout == layout);
  }

  return match;
}

unsigned int CAEEncoderFFmpeg::BuildChannelLayout(const int64_t ffmap, CAEChannelInfo& layout)
{
  /* build the channel layout and count the channels */
  layout.Reset();
  if (ffmap & AV_CH_FRONT_LEFT           ) layout += AE_CH_FL  ;
  if (ffmap & AV_CH_FRONT_RIGHT          ) layout += AE_CH_FR  ;
  if (ffmap & AV_CH_FRONT_CENTER         ) layout += AE_CH_FC  ;
  if (ffmap & AV_CH_LOW_FREQUENCY        ) layout += AE_CH_LFE ;
  if (ffmap & AV_CH_BACK_LEFT            ) layout += AE_CH_BL  ;
  if (ffmap & AV_CH_BACK_RIGHT           ) layout += AE_CH_BR  ;
  if (ffmap & AV_CH_FRONT_LEFT_OF_CENTER ) layout += AE_CH_FLOC;
  if (ffmap & AV_CH_FRONT_RIGHT_OF_CENTER) layout += AE_CH_FROC;
  if (ffmap & AV_CH_BACK_CENTER          ) layout += AE_CH_BC  ;
  if (ffmap & AV_CH_SIDE_LEFT            ) layout += AE_CH_SL  ;
  if (ffmap & AV_CH_SIDE_RIGHT           ) layout += AE_CH_SR  ;
  if (ffmap & AV_CH_TOP_CENTER           ) layout += AE_CH_TC  ;
  if (ffmap & AV_CH_TOP_FRONT_LEFT       ) layout += AE_CH_TFL ;
  if (ffmap & AV_CH_TOP_FRONT_CENTER     ) layout += AE_CH_TFC ;
  if (ffmap & AV_CH_TOP_FRONT_RIGHT      ) layout += AE_CH_TFR ;
  if (ffmap & AV_CH_TOP_BACK_LEFT        ) layout += AE_CH_TBL ;
  if (ffmap & AV_CH_TOP_BACK_CENTER      ) layout += AE_CH_TBC ;
  if (ffmap & AV_CH_TOP_BACK_RIGHT       ) layout += AE_CH_TBR ;

  return layout.Count();
}

bool CAEEncoderFFmpeg::Initialize(AEAudioFormat& format, bool allow_planar_input)
{
  Reset();

  const AVCodec* codec = nullptr;

  const bool truehd = format.m_streamInfo.m_type == CAEStreamInfo::STREAM_TYPE_TRUEHD;
  if (truehd)
  {
    m_CodecName = "TrueHD";
    m_CodecID = AV_CODEC_ID_TRUEHD;
    m_BitRate = 0;
    codec = avcodec_find_encoder(m_CodecID);
    if (!codec)
    {
      CLog::Log(LOGERROR, "CAEEncoderFFmpeg::Initialize - TrueHD encoder not available");
      return false;
    }
  }

  if (format.m_streamInfo.m_type == CAEStreamInfo::STREAM_TYPE_EAC3)
  {
    m_CodecName = "EAC3";
    m_CodecID = AV_CODEC_ID_EAC3;
    m_BitRate = EAC3_ENCODE_BITRATE;
    codec = avcodec_find_encoder(m_CodecID);
    if (!codec)
    {
      CLog::Log(LOGWARNING,
                "CAEEncoderFFmpeg::Initialize - EAC3 encoder not available, falling back to AC3");
      format.m_streamInfo.m_type = CAEStreamInfo::STREAM_TYPE_AC3;
    }
  }

  if (format.m_streamInfo.m_type == CAEStreamInfo::STREAM_TYPE_AC3)
  {
    m_CodecName = "AC3";
    m_CodecID = AV_CODEC_ID_AC3;
    m_BitRate = AC3_ENCODE_BITRATE;
    codec = avcodec_find_encoder(m_CodecID);
  }

  /* check we got the codec */
  if (!codec)
    return false;

  m_CodecCtx = avcodec_alloc_context3(codec);
  if (!m_CodecCtx)
    return false;

  m_CodecCtx->bit_rate = m_BitRate;
  m_CodecCtx->sample_rate = format.m_sampleRate;

  uint64_t channelLayout = AV_CH_LAYOUT_5POINT1_BACK;
  if (truehd)
  {
    // ffmpeg's (experimental) TrueHD encoder takes planar S32/S16 and at most 5.1(side)
    m_CodecCtx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    m_CodecCtx->bits_per_raw_sample = 24;
    channelLayout = AV_CH_LAYOUT_5POINT1;
  }
  else if (format.m_channelLayout.IsLayoutValid())
  {
    const AVChannelLayout* channelLayouts = nullptr;
    int numLayouts = 0;
    avcodec_get_supported_config(m_CodecCtx, codec, AV_CODEC_CONFIG_CHANNEL_LAYOUT, 0,
                                 reinterpret_cast<const void**>(&channelLayouts), &numLayouts);

    std::vector<CAEChannelInfo> layouts;
    layouts.reserve(numLayouts);
    for (int i = 0; i < numLayouts; ++i)
    {
      layouts.emplace_back(CAEUtil::GetAEChannelLayout(channelLayouts[i].u.mask));
    }

    const int best = format.m_channelLayout.BestMatch(layouts);
    format.m_channelLayout = layouts[best];
    channelLayout = CAEUtil::GetAVChannelLayout(format.m_channelLayout);
  }

  av_channel_layout_uninit(&m_CodecCtx->ch_layout);
  av_channel_layout_from_mask(&m_CodecCtx->ch_layout, channelLayout);

  const AVSampleFormat* sampleFmts = nullptr;
  int numFmts = 0;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 12, 100)
  avcodec_get_supported_config(m_CodecCtx, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                               reinterpret_cast<const void**>(&sampleFmts), &numFmts);
#else
  sampleFmts = codec->sample_fmts;
  for (numFmts = 0; sampleFmts[numFmts] != AV_SAMPLE_FMT_NONE; ++numFmts)
    ;
#endif

  /* select a suitable data format */
  if (sampleFmts)
  {
    bool hasFloat  = false;
    bool hasDouble = false;
    bool hasS32 = false;
    bool hasS16 = false;
    bool hasU8 = false;
    bool hasFloatP = false;
    bool hasS32P = false;
    bool hasS16P = false;
    bool hasUnknownFormat = false;

    for (int i = 0; i < numFmts; ++i)
    {
      switch (sampleFmts[i])
      {
        case AV_SAMPLE_FMT_FLT: hasFloat  = true; break;
        case AV_SAMPLE_FMT_DBL: hasDouble = true; break;
        case AV_SAMPLE_FMT_S32: hasS32    = true; break;
        case AV_SAMPLE_FMT_S16: hasS16    = true; break;
        case AV_SAMPLE_FMT_U8 : hasU8     = true; break;
        case AV_SAMPLE_FMT_S32P:
          if (allow_planar_input)
            hasS32P = true;
          else
            hasUnknownFormat = true;
          break;
        case AV_SAMPLE_FMT_S16P:
          if (allow_planar_input)
            hasS16P = true;
          else
            hasUnknownFormat = true;
          break;
        case AV_SAMPLE_FMT_FLTP:
          if (allow_planar_input)
            hasFloatP  = true;
          else
            hasUnknownFormat = true;
          break;
        case AV_SAMPLE_FMT_NONE:
          continue;
        default: hasUnknownFormat = true; break;
      }
    }

    if (hasFloat)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_FLT;
      format.m_dataFormat = AE_FMT_FLOAT;
    }
    else if (hasFloatP)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
      format.m_dataFormat = AE_FMT_FLOATP;
    }
    else if (hasDouble)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_DBL;
      format.m_dataFormat = AE_FMT_DOUBLE;
    }
    else if (hasS32)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_S32;
      format.m_dataFormat = AE_FMT_S32NE;
    }
    else if (hasS32P)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_S32P;
      format.m_dataFormat = AE_FMT_S32NEP;
    }
    else if (hasS16P)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_S16P;
      format.m_dataFormat = AE_FMT_S16NEP;
    }
    else if (hasS16)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_S16;
      format.m_dataFormat = AE_FMT_S16NE;
    }
    else if (hasU8)
    {
      m_CodecCtx->sample_fmt = AV_SAMPLE_FMT_U8;
      format.m_dataFormat = AE_FMT_U8;
    }
    else if (hasUnknownFormat)
    {
      m_CodecCtx->sample_fmt = sampleFmts[0];
      format.m_dataFormat = AE_FMT_FLOAT;
      CLog::LogF(LOGWARNING, "Unknown audio format, trying first format ({})", sampleFmts[0]);
    }
    else
    {
      CLog::Log(
          LOGERROR,
          "CAEEncoderFFmpeg::Initialize - Unable to find a suitable data format for the codec ({})",
          m_CodecName);
      av_channel_layout_uninit(&m_CodecCtx->ch_layout);
      avcodec_free_context(&m_CodecCtx);
      return false;
    }
  }

  if (truehd)
  {
    if (m_CodecCtx->sample_fmt != AV_SAMPLE_FMT_S32P || !allow_planar_input)
    {
      CLog::Log(LOGERROR, "CAEEncoderFFmpeg::Initialize - TrueHD needs planar input");
      av_channel_layout_uninit(&m_CodecCtx->ch_layout);
      avcodec_free_context(&m_CodecCtx);
      return false;
    }
    format.m_dataFormat = AE_FMT_FLOATP; // converted to S32P inside EncodeTrueHD
  }

  uint64_t mask = m_CodecCtx->ch_layout.u.mask;
  av_channel_layout_uninit(&m_CodecCtx->ch_layout);
  av_channel_layout_from_mask(&m_CodecCtx->ch_layout, mask);
  m_CodecCtx->ch_layout.nb_channels = BuildChannelLayout(mask, m_Layout);

  /* open the codec */
  if (avcodec_open2(m_CodecCtx, codec, NULL))
  {
    av_channel_layout_uninit(&m_CodecCtx->ch_layout);
    avcodec_free_context(&m_CodecCtx);
    return false;
  }

  format.m_frames = m_CodecCtx->frame_size;
  if (truehd)
  {
    m_auFrames = m_CodecCtx->frame_size > 0 ? m_CodecCtx->frame_size : 40;
    format.m_frames = m_auFrames * MAT_AUS; // one MAT frame per engine buffer
    m_matPacker = std::make_unique<CPackerMAT>();
    m_matFrames.clear();
  }
  int channels = m_CodecCtx->ch_layout.nb_channels;
  format.m_frameSize = channels * (CAEUtil::DataFormatToBits(format.m_dataFormat) >> 3);
  format.m_channelLayout = m_Layout;

  m_CurrentFormat = format;
  m_NeededFrames = format.m_frames;
  m_OutputRatio = m_OutputSize ? (double)m_NeededFrames / m_OutputSize : 0.0;
  m_SampleRateMul = 1.0 / (double)m_CodecCtx->sample_rate;

  CLog::Log(LOGINFO, "CAEEncoderFFmpeg::Initialize - {} encoder ready", m_CodecName);
  return true;
}

void CAEEncoderFFmpeg::Reset()
{
  m_BufferSize = 0;
  m_matFrames.clear();
  if (m_matPacker)
    m_matPacker = std::make_unique<CPackerMAT>();
}

unsigned int CAEEncoderFFmpeg::GetBitRate()
{
  return m_BitRate;
}

AVCodecID CAEEncoderFFmpeg::GetCodecID()
{
  return m_CodecID;
}

unsigned int CAEEncoderFFmpeg::GetFrames()
{
  return m_NeededFrames;
}

int CAEEncoderFFmpeg::EncodeTrueHD(uint8_t* in, int in_size, uint8_t* out, int out_size)
{
  // in: planar float samples for MAT_AUS access units, planes are in_size / channels apart
  const int channels = m_CodecCtx->ch_layout.nb_channels;
  const int bps = sizeof(float);
  const int planeStride = in_size / channels;
  std::vector<int32_t> conv(static_cast<size_t>(channels) * m_auFrames);
  AVFrame* frame = av_frame_alloc();
  AVPacket* pkt = av_packet_alloc();
  if (!frame || !pkt)
  {
    av_frame_free(&frame);
    av_packet_free(&pkt);
    return 0;
  }

  for (unsigned int i = 0; i < MAT_AUS; i++)
  {
    av_frame_unref(frame);
    frame->nb_samples = m_auFrames;
    frame->format = m_CodecCtx->sample_fmt;
    av_channel_layout_copy(&frame->ch_layout, &m_CodecCtx->ch_layout);
    for (int p = 0; p < channels && p < AV_NUM_DATA_POINTERS; p++)
    {
      const float* src = reinterpret_cast<const float*>(in + static_cast<size_t>(p) * planeStride) +
                         static_cast<size_t>(i) * m_auFrames;
      int32_t* dst = conv.data() + static_cast<size_t>(p) * m_auFrames;
      for (unsigned int n = 0; n < m_auFrames; n++)
      {
        float v = src[n];
        v = v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
        dst[n] = static_cast<int32_t>(lrintf(v * 8388607.0f)) << 8; // 24 bit, left justified
      }
      frame->data[p] = reinterpret_cast<uint8_t*>(dst);
    }
    frame->extended_data = frame->data;
    frame->linesize[0] = m_auFrames * sizeof(int32_t);

    int err = avcodec_send_frame(m_CodecCtx, frame);
    if (err < 0)
    {
      CLog::LogF(LOGERROR, "TrueHD send_frame failed: {}", FFMpegErrorToString(err));
      break;
    }
    while ((err = avcodec_receive_packet(m_CodecCtx, pkt)) >= 0)
    {
      if (m_matPacker->PackTrueHD(pkt->data, pkt->size))
        m_matFrames.push_back(m_matPacker->GetOutputFrame());
      av_packet_unref(pkt);
    }
  }
  av_frame_free(&frame);
  av_packet_free(&pkt);

  if (m_matFrames.empty())
    return 0; // encoder/packer still priming
  std::vector<uint8_t> mat = std::move(m_matFrames.front());
  m_matFrames.pop_front();
  if (static_cast<int>(mat.size()) > out_size)
  {
    CLog::LogF(LOGERROR, "MAT frame ({}) bigger than buffer ({})", mat.size(), out_size);
    return 0;
  }
  memcpy(out, mat.data(), mat.size());
  return static_cast<int>(mat.size());
}

int CAEEncoderFFmpeg::Encode(uint8_t *in, int in_size, uint8_t *out, int out_size)
{
  if (m_CodecCtx && m_CodecID == AV_CODEC_ID_TRUEHD)
    return EncodeTrueHD(in, in_size, out, out_size);

  int size = 0;
  int err = AVERROR_UNKNOWN;
  AVFrame* frame = nullptr;
  AVPacket* pkt = nullptr;

  if (!m_CodecCtx)
    return size;

  try
  {
    /* allocate the input frame and output packet
     * sadly, we have to alloc/dealloc it everytime since we have no guarantee the
     * data argument will be constant over iterated calls and the frame needs to
     * setup pointers inside data */
    frame = av_frame_alloc();
    pkt = av_packet_alloc();
    if (!frame || !pkt)
      throw FFMpegException(
          "Failed to allocate \"AVFrame\" or \"AVPacket\" for encoding (error '{}')",
          strerror(errno));

    frame->nb_samples = m_CodecCtx->frame_size;
    frame->format = m_CodecCtx->sample_fmt;
    av_channel_layout_uninit(&frame->ch_layout);
    av_channel_layout_copy(&frame->ch_layout, &m_CodecCtx->ch_layout);
    int channelNum = m_CodecCtx->ch_layout.nb_channels;

    avcodec_fill_audio_frame(frame, channelNum, m_CodecCtx->sample_fmt, in, in_size, 0);

    /* encode it */
    err = avcodec_send_frame(m_CodecCtx, frame);
    if (err < 0)
      throw FFMpegException("Error sending a frame for encoding (error '{}')",
                            FFMpegErrorToString(err));

    err = avcodec_receive_packet(m_CodecCtx, pkt);
    //! @TODO: This is a workaround for our current design. The caller should be made
    // aware of the potential error values to use the ffmpeg API in a proper way, which means
    // copying with EAGAIN and multiple packet output.
    // For the current situation there is a relationship implicitly assumed of:
    // 1 frame in - 1 packet out. This holds true in practice but the API does not guarantee it.
    if (err >= 0)
    {
      if (pkt->size <= out_size)
      {
        memset(out, 0, out_size);
        memcpy(out, pkt->data, pkt->size);
        size = pkt->size;
      }
      else
      {
        CLog::LogF(LOGERROR, "Encoded pkt size ({}) is bigger than buffer ({})", pkt->size,
                   out_size);
      }
      av_packet_unref(pkt);
    }
    else
    {
      CLog::LogF(LOGERROR, "Error receiving encoded packet ({})", err);
    }
  }
  catch (const FFMpegException& caught)
  {
    CLog::LogF(LOGERROR, "{}", caught.what());
  }

  av_channel_layout_uninit(&frame->ch_layout);

  /* free temporary data */
  av_frame_free(&frame);

  /* free the packet */
  av_packet_free(&pkt);

  /* return the number of frames used */
  return size;
}

double CAEEncoderFFmpeg::GetDelay(unsigned int bufferSize)
{
  if (!m_CodecCtx)
    return 0;

  int frames = m_CodecCtx->delay;
  if (m_BufferSize)
    frames += m_NeededFrames;

  return ((double)frames + ((double)bufferSize * m_OutputRatio)) * m_SampleRateMul;
}

