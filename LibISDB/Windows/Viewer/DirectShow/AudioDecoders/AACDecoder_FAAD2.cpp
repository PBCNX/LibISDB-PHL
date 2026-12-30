/*
  LibISDB
  Copyright(c) 2017-2020 DBCTRADO

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/
// AAC-LATM/LOAS path adapted from TVTest-ISDBTb-Internacional by sbstian1 (GPL-2.0-or-later). See NOTICE.

/**
 @file   AACDecoder_FAAD2.cpp
 @brief  AAC デコーダ (FAAD2)
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "AACDecoder_FAAD2.hpp"
#include <algorithm>

#include "../../../../../Thirdparty/faad2/include/neaacdec.h"
// ダウンミックス係数のパラメータ取得にFAAD2の内部情報が必要
#define HAVE_CONFIG_H
#pragma include_alias("neaacdec.h", "../../../../../Thirdparty/faad2/include/neaacdec.h")
#include "../../../../../Thirdparty/faad2/libfaad/common.h"
#include "../../../../../Thirdparty/faad2/libfaad/structs.h"

#include "../../../../Base/DebugDef.hpp"


#pragma comment(lib, "libfaad.lib")


namespace LibISDB::DirectShow
{

namespace
{

	constexpr double kInvSqrt2 = 0.7071067811865475244;

	const int16_t * DownmixToStereo(const int16_t *pSrc, size_t Samples, int Channels, std::vector<int16_t> *pBuffer)
	{
		pBuffer->resize(Samples * 2);
		int16_t *pDst = pBuffer->data();
		for (size_t i = 0; i < Samples; i++) {
			const int16_t *p = pSrc + i * Channels;
			const double Center = p[0];
			double Left = p[1] + Center * kInvSqrt2;
			double Right = p[2] + Center * kInvSqrt2;
			if (Channels == 4) {
				Left += p[3] * kInvSqrt2;
				Right += p[3] * kInvSqrt2;
			} else if (Channels == 5) {
				Left += p[3] * kInvSqrt2;
				Right += p[4] * kInvSqrt2;
			}
			const int LeftValue = static_cast<int>(Left);
			const int RightValue = static_cast<int>(Right);
			pDst[i * 2 + 0] = static_cast<int16_t>(std::clamp(LeftValue, -32768, 32767));
			pDst[i * 2 + 1] = static_cast<int16_t>(std::clamp(RightValue, -32768, 32767));
		}
		return pDst;
	}

	bool IsDualMono(const void *pDecoder, int Channels)
	{
		if (Channels != 2)
			return false;
		const NeAACDecStruct *pDec = static_cast<const NeAACDecStruct *>(pDecoder);
		return pDec->fr_ch_ele == 2;
	}

	void DetectAACTransportFormat(const uint8_t *pData, size_t DataSize, bool *pHasADTS, bool *pHasLOAS) noexcept
	{
		*pHasADTS = false;
		*pHasLOAS = false;

		if (pData == nullptr || DataSize < 7)
			return;

		for (size_t i = 0; i + 7 <= DataSize; ++i) {
			if (pData[i] == 0xFF && (pData[i + 1] & 0xF6) == 0xF0) {
				const uint8_t SFI = (pData[i + 2] & 0x3C) >> 2;
				const uint16_t FrameLen = static_cast<uint16_t>(
					((pData[i + 3] & 0x03) << 11) | (pData[i + 4] << 3) | ((pData[i + 5] & 0xE0) >> 5));
				if (SFI < 12 && FrameLen >= 7 && FrameLen <= 4096) {
					const size_t NextPos = i + FrameLen;
					if (NextPos + 3 <= DataSize) {
						if (pData[NextPos] == 0xFF && (pData[NextPos + 1] & 0xF6) == 0xF0
								&& ((pData[NextPos + 2] & 0x3C) >> 2) == SFI) {
							*pHasADTS = true;
							break;
						}
					} else if (i == 0 && FrameLen == DataSize) {
						*pHasADTS = true;
						break;
					}
				}
			}
		}

		for (size_t i = 0; i + 4 <= DataSize; ++i) {
			if (pData[i] == 0x56 && (pData[i + 1] & 0xE0) == 0xE0) {
				const uint16_t MuxLen = static_cast<uint16_t>(((pData[i + 1] & 0x1F) << 8) | pData[i + 2]);
				if (MuxLen >= 6 && MuxLen <= 4096) {
					const size_t NextPos = i + 3 + MuxLen;
					if (NextPos + 3 <= DataSize) {
						const uint16_t NextMuxLen = static_cast<uint16_t>(((pData[NextPos + 1] & 0x1F) << 8) | pData[NextPos + 2]);
						if (pData[NextPos] == 0x56 && (pData[NextPos + 1] & 0xE0) == 0xE0
								&& NextMuxLen >= 6 && NextMuxLen <= 4096) {
							*pHasLOAS = true;
							break;
						}
					} else if (i == 0 && 3 + MuxLen == DataSize) {
						*pHasLOAS = true;
						break;
					}
				}
			}
		}
	}

}


void AACDecoder_FAAD2::GetVersion(std::string *pVersion)
{
	char *pID;
	::NeAACDecGetVersion(&pID, nullptr);
	*pVersion = pID;
}


AACDecoder_FAAD2::AACDecoder_FAAD2() noexcept
	: m_hDecoder(nullptr)
	, m_InitRequest(false)
	, m_LastChannelConfig(0xFF)
	, m_LATMConfigured(false)
	, m_LATMSyncErrorCount(0)
	, m_LATMDecodedFrame(false)
{
}


AACDecoder_FAAD2::~AACDecoder_FAAD2()
{
	Close();
}


bool AACDecoder_FAAD2::IsOpened() const
{
	return m_hDecoder != nullptr;
}


int AACDecoder_FAAD2::GetPendingOutputFrames() const
{
	return m_LATMUnpacker.HasPendingFrame() ? 1 : 0;
}


bool AACDecoder_FAAD2::Open()
{
	m_LATMUnpacker.Reset();
	return AACDecoder::Open();
}


void AACDecoder_FAAD2::Close()
{
	AACDecoder::Close();
	m_LATMUnpacker.Reset();
}


bool AACDecoder_FAAD2::Reset()
{
	m_LATMUnpacker.Reset();
	m_LATMConfigured = false;
	m_LATMSyncErrorCount = 0;
	m_LATMDecodedFrame = false;
	return AACDecoder::Reset();
}


bool AACDecoder_FAAD2::GetChannelMap(int Channels, int *pMap) const
{
	switch (Channels) {
	case 2:
		pMap[CHANNEL_2_L] = 0;
		pMap[CHANNEL_2_R] = 1;
		break;

	case 6:
		pMap[CHANNEL_6_FL]  = 1;
		pMap[CHANNEL_6_FR]  = 2;
		pMap[CHANNEL_6_FC]  = 0;
		pMap[CHANNEL_6_LFE] = 5;
		pMap[CHANNEL_6_BL]  = 3;
		pMap[CHANNEL_6_BR]  = 4;
		break;

	default:
		return false;
	}

	return true;
}


bool AACDecoder_FAAD2::GetDownmixInfo(ReturnArg<DownmixInfo> Info) const
{
	if (!Info)
		return false;

	// 5.1chダウンミックス設定
	/*
	ダウンミックス計算式 (STD-B21 6.2.1)
	┌─┬──┬─┬───┬───────────┐
	│*1│*2  │*3│kの値 │計算式(*4)            │
	├─┼──┼─┼───┼───────────┤
	│ 1│ 0/1│ 0│1/√2 │Set1                  │
	│  │    │ 1│1/2   │Lt=L+1/√2*C＋k*Ls    │
	│  │    │ 2│1/2√2│Rt=R+1/√2*C＋k*Rs    │
	│  │    │ 3│0     │                      │
	├─┼──┼─┼───┼───────────┤
	│ 0│    │  │      │Set3                  │
	│  │    │  │      │Lt=L+1/√2*C＋1/√2*Ls│
	│  │    │  │      │Rt=R+1/√2*C＋1/√2*Rs│
	└─┴──┴─┴───┴───────────┘
	*1 matrix_mixdown_idx_present
	*2 pseudo_surround_enable
	*3 matrix_mixdown_idx
	*4 L=Left, R=Right, C=Center, Ls=Rear left, Rs=Rear right

	STD-B21 5.3版より前は、最終的に Lt/Rt に 1/√2 を乗じる規定(STD-B21 付属4参照)
	ただしTVTestでは元々この規定は無視していた
	*/

	constexpr double PSQR = 1.0 / 1.4142135623730950488016887242097;

	Info->Center = PSQR;
	Info->Front  = 1.0;
	Info->Rear   = PSQR;
	Info->LFE    = 0.0;

	if (m_hDecoder) {
		const NeAACDecStruct *pDec = static_cast<const NeAACDecStruct *>(m_hDecoder);

		if (pDec->pce.matrix_mixdown_idx_present) {
			static const double k[4] = {PSQR, 0.5, 0.5 * PSQR, 0.0};
			Info->Rear = pDec->pce.matrix_mixdown_idx <= 3 ? k[pDec->pce.matrix_mixdown_idx] : PSQR;
		}
	}

	return true;
}


bool AACDecoder_FAAD2::OpenDecoder()
{
	CloseDecoder();

	// FAAD2オープン
	m_hDecoder = ::NeAACDecOpen();
	if (m_hDecoder == nullptr)
		return false;

	// デフォルト設定取得
	NeAACDecConfigurationPtr pDecodeConfig = ::NeAACDecGetCurrentConfiguration(m_hDecoder);

	// デコーダ設定
	pDecodeConfig->defObjectType = LC;
	pDecodeConfig->defSampleRate = 48000UL;
	pDecodeConfig->outputFormat = FAAD_FMT_16BIT;
	pDecodeConfig->downMatrix = 0;
	pDecodeConfig->useOldADTSFormat = 0;

	if (!::NeAACDecSetConfiguration(m_hDecoder, pDecodeConfig)) {
		Close();
		return false;
	}

	m_InitRequest = true;
	m_LastChannelConfig = 0xFF;
	m_DecodeError = false;
	m_LATMConfigured = false;
	m_LATMSyncErrorCount = 0;
	m_LATMDecodedFrame = false;

	return true;
}


void AACDecoder_FAAD2::CloseDecoder()
{
	// FAAD2クローズ
	if (m_hDecoder != nullptr) {
		::NeAACDecClose(m_hDecoder);
		m_hDecoder = nullptr;
	}
}


bool AACDecoder_FAAD2::DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr) {
		return false;
	}

	// 初回フレーム解析
	if (m_InitRequest || (pFrame->GetChannelConfig() != m_LastChannelConfig)) {
		if (!m_InitRequest) {
			// チャンネル設定が変化した、デコーダリセット
			LIBISDB_TRACE(
				LIBISDB_STR("AACDecoder_FAAD2::DecodeFrame() Channel config changed {} -> {}\n"),
				m_LastChannelConfig,
				pFrame->GetChannelConfig());
			if (!ResetDecoder())
				return false;
		}

		unsigned long SampleRate;
		unsigned char Channels;
		if (::NeAACDecInit(m_hDecoder,
				const_cast<unsigned char *>(pFrame->GetData()),
				static_cast<unsigned long>(pFrame->GetSize()),
				&SampleRate, &Channels) < 0) {
			return false;
		}

		m_InitRequest = false;
		m_LastChannelConfig = pFrame->GetChannelConfig();
	}

	// デコード
	NeAACDecFrameInfo FrameInfo;

	const uint8_t *pPCMBuffer =
		static_cast<uint8_t *>(
			::NeAACDecDecode(
				m_hDecoder, &FrameInfo,
				const_cast<unsigned char *>(pFrame->GetData()),
				static_cast<unsigned long>(pFrame->GetSize())));

	bool OK = false;

	if (FrameInfo.error == 0) {
		const int DecodedChannels = FrameInfo.channels;
		const bool Downmix = DecodedChannels >= 3 && DecodedChannels <= 5;
		const uint8_t *pOutput = pPCMBuffer;
		if (Downmix && FrameInfo.samples > 0)
			pOutput = reinterpret_cast<const uint8_t *>(
				DownmixToStereo(reinterpret_cast<const int16_t *>(pPCMBuffer),
					FrameInfo.samples / DecodedChannels, DecodedChannels, &m_DownmixBuffer));
		m_AudioInfo.Frequency = FrameInfo.samplerate;
		m_AudioInfo.ChannelCount = Downmix ? 2 : DecodedChannels;
		// FAADではモノラルが2chにデコードされる
		if ((DecodedChannels == 2) && (m_LastChannelConfig == 1))
			m_AudioInfo.OriginalChannelCount = 1;
		else
			m_AudioInfo.OriginalChannelCount = DecodedChannels;
		m_AudioInfo.DualMono = (DecodedChannels == 2) && (m_LastChannelConfig == 0);
		if (FrameInfo.samples > 0) {
			Info->pData = pOutput;
			Info->SampleCount = FrameInfo.samples / DecodedChannels;
			Info->Info = m_AudioInfo;
			Info->Discontinuity = m_DecodeError;
			OK = true;
		}
	} else {
		// エラー発生
		LIBISDB_TRACE(
			"NeAACDecDecode() error \"{}\"\n",
			NeAACDecGetErrorMessage(FrameInfo.error));

		// リセットする
		ResetDecoder();
	}

	return OK;
}


bool AACDecoder_FAAD2::InitLATMConfig(const std::vector<uint8_t> &Config)
{
	if (!ResetDecoder())
		return false;

	unsigned long SampleRate = 0;
	unsigned char Channels = 0;
	if (::NeAACDecInit2(m_hDecoder,
			const_cast<unsigned char *>(Config.data()),
			static_cast<unsigned long>(Config.size()),
			&SampleRate, &Channels) < 0)
		return false;

	m_LATMConfigured = true;
	m_InitRequest = false;
	m_LATMSyncErrorCount = 0;

	return true;
}


bool AACDecoder_FAAD2::OnADTSParseFailure(const uint8_t *pData, size_t DataSize)
{
	bool HasADTS = false;
	bool HasLOAS = false;

	DetectAACTransportFormat(pData, DataSize, &HasADTS, &HasLOAS);
	if (HasLOAS && !HasADTS) {
		LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FAAD2::OnADTSParseFailure auto-switching ADTS -> LOAS\n"));
		m_LATMMode = true;
		m_LATMUnpacker.Reset();
		if (!ResetDecoder())
			return false;
		m_InitRequest = true;
		return true;
	}

	return false;
}


bool AACDecoder_FAAD2::DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr || !Info)
		return false;

	Info->SampleCount = 0;

	if (pData != nullptr && pDataSize != nullptr && *pDataSize >= 7) {
		bool HasADTS = false;
		bool HasLOAS = false;
		DetectAACTransportFormat(pData, *pDataSize, &HasADTS, &HasLOAS);
		if (HasADTS && !HasLOAS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FAAD2::DecodeStream auto-switching LOAS -> ADTS\n"));
			m_LATMMode = false;
			m_LATMUnpacker.Reset();
			if (!ResetDecoder())
				return false;
			m_InitRequest = true;
			*pDataSize = 0;
			return true;
		}
	}

	if (pData != nullptr && pDataSize != nullptr) {
		const size_t InputSize = *pDataSize;
		if (InputSize > 0) {
			const uint64_t ResyncBefore = m_LATMUnpacker.GetResyncBytes();
			m_LATMUnpacker.Feed(pData, InputSize);
			if (m_LATMUnpacker.GetResyncBytes() > ResyncBefore)
				m_LATMSyncErrorCount++;
		}
		*pDataSize = InputSize;
	} else if (pDataSize != nullptr) {
		*pDataSize = 0;
	}

	for (;;) {
		LATMUnpacker::Event Event;
		if (!m_LATMUnpacker.PopEvent(&Event))
			break;

		if (Event.Type == LATMUnpacker::EventType::Config) {
			if (!InitLATMConfig(Event.Data)) {
				LIBISDB_TRACE(
					LIBISDB_STR("AACDecoder_FAAD2: invalid LATM AudioSpecificConfig ({} bytes)\n"),
					Event.Data.size());
				m_LATMConfigured = false;
			}
			continue;
		}

		if (!m_LATMConfigured)
			continue;

		NeAACDecFrameInfo FrameInfo;
		const uint8_t *pPCMBuffer = static_cast<uint8_t *>(
			::NeAACDecDecode(
				m_hDecoder, &FrameInfo,
				const_cast<unsigned char *>(Event.Data.data()),
				static_cast<unsigned long>(Event.Data.size())));

		if (FrameInfo.error == 0) {
			if (FrameInfo.samples > 0 && FrameInfo.channels > 0) {
				m_StreamDecodeStats.DecodedFrames++;
				const int DecodedChannels = FrameInfo.channels;
				const bool Downmix = DecodedChannels >= 3 && DecodedChannels <= 5;
				const uint8_t *pOutput = pPCMBuffer;
				if (Downmix)
					pOutput = reinterpret_cast<const uint8_t *>(
						DownmixToStereo(reinterpret_cast<const int16_t *>(pPCMBuffer),
							FrameInfo.samples / DecodedChannels, DecodedChannels, &m_DownmixBuffer));
				m_AudioInfo.Frequency = FrameInfo.samplerate;
				m_AudioInfo.ChannelCount = Downmix ? 2 : DecodedChannels;
				if ((DecodedChannels == 2) && (m_LATMUnpacker.GetStreamConfig().ChannelConfig == 1))
					m_AudioInfo.OriginalChannelCount = 1;
				else
					m_AudioInfo.OriginalChannelCount = DecodedChannels;
				m_AudioInfo.DualMono = IsDualMono(m_hDecoder, DecodedChannels)
					&& (m_LATMUnpacker.GetStreamConfig().ChannelConfig == 0);
				Info->pData = pOutput;
				Info->SampleCount = FrameInfo.samples / DecodedChannels;
				Info->Info = m_AudioInfo;
				Info->Discontinuity = m_DecodeError;
				m_DecodeError = false;
				m_LATMSyncErrorCount = 0;
				m_LATMDecodedFrame = true;
				return true;
			}
			m_StreamDecodeStats.FailedFrames++;
		} else {
			LIBISDB_TRACE("NeAACDecDecode() error \"{}\"\n", NeAACDecGetErrorMessage(FrameInfo.error));
			m_DecodeError = true;
			m_StreamDecodeStats.FailedFrames++;
		}
	}

	Info->SampleCount = 0;
	return true;
}


} // namespace LibISDB::DirectShow
