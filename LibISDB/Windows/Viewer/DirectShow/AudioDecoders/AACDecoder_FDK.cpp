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
 @file   AACDecoder_FDK.cpp
 @brief  AAC デコーダ (FDK_AAC)
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"


#ifdef LIBISDB_HAS_FDK_AAC


#include "AACDecoder_FDK.hpp"

// プロジェクトかファイルのプロパティで、追加のインクルードディレクトリを指定した方がいいかも
#pragma include_alias("machine_type.h", "../../../../../Thirdparty/fdk-aac/cpp/libSYS/include/machine_type.h")
#pragma include_alias("FDK_audio.h", "../../../../../Thirdparty/fdk-aac/cpp/libSYS/include/FDK_audio.h")
#pragma include_alias("genericStds.h", "../../../../../Thirdparty/fdk-aac/cpp/libSYS/include/genericStds.h")
#include "../../../../../Thirdparty/fdk-aac/cpp/libAACdec/include/aacdecoder_lib.h"

#include "../../../../Base/DebugDef.hpp"


#pragma comment(lib, "fdk-aac.lib")


namespace LibISDB::DirectShow
{


void AACDecoder_FDK::GetVersion(std::string *pVersion)
{
	LIB_INFO InfoList[FDK_MODULE_LAST];

	::FDKinitLibInfo(InfoList);
	::aacDecoder_GetLibInfo(InfoList);

	for (const LIB_INFO &Info : InfoList) {
		if (Info.module_id == FDK_AACDEC) {
			*pVersion = Info.versionStr;
			return;
		}
	}

	pVersion->clear();
}


AACDecoder_FDK::AACDecoder_FDK() noexcept
	: m_hDecoder(nullptr)
	, m_LastChannelConfig(0xFF)
{
}


AACDecoder_FDK::~AACDecoder_FDK()
{
	Close();
}


bool AACDecoder_FDK::Open()
{
	if (!AACDecoder::Open())
		return false;

	constexpr size_t PCM_BUFFER_SIZE = 6 * sizeof(int16_t) * 4096;
	if (m_PCMBuffer.AllocateBuffer(PCM_BUFFER_SIZE) < PCM_BUFFER_SIZE) {
		Close();
		return false;
	}

	return true;
}


void AACDecoder_FDK::Close()
{
	AACDecoder::Close();

	m_PCMBuffer.FreeBuffer();
}


bool AACDecoder_FDK::IsOpened() const
{
	return m_hDecoder != nullptr;
}


bool AACDecoder_FDK::GetChannelMap(int Channels, int *pMap) const
{
	switch (Channels) {
	case 2:
		pMap[CHANNEL_2_L] = 0;
		pMap[CHANNEL_2_R] = 1;
		break;

	case 6:
		pMap[CHANNEL_6_FL]  = 0;
		pMap[CHANNEL_6_FR]  = 1;
		pMap[CHANNEL_6_FC]  = 2;
		pMap[CHANNEL_6_LFE] = 3;
		pMap[CHANNEL_6_BL]  = 4;
		pMap[CHANNEL_6_BR]  = 5;
		break;

	default:
		return false;
	}

	return true;
}


bool AACDecoder_FDK::GetDownmixInfo(ReturnArg<DownmixInfo> Info) const
{
	if (!Info)
		return false;

	constexpr double PSQR = 1.0 / 1.4142135623730950488016887242097;

	Info->Center = PSQR;
	Info->Front  = 1.0;
	Info->Rear   = PSQR;
	Info->LFE    = 0.0;

	return true;
}


bool AACDecoder_FDK::OpenDecoder()
{
	CloseDecoder();

	// FDK AAC オープン
	// LATM/LOAS opens as TT_MP4_LOAS, ADTS as TT_MP4_ADTS; an open decoder keeps its transport.
	const TRANSPORT_TYPE Transport = m_LATMMode ? TT_MP4_LOAS : TT_MP4_ADTS;
	m_hDecoder = ::aacDecoder_Open(Transport, 1);
	if (m_hDecoder == nullptr)
		return false;

	// デコーダのパラメータを設定
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_OUTPUT_CHANNEL_MAPPING, 1);
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_MAX_OUTPUT_CHANNELS, 6);
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_LIMITER_ENABLE, 0);

	m_LastChannelConfig = 0xFF;
	m_DecodeError = false;
	m_HasDecodedFrame = false;
	m_SyncErrorCount = 0;

	return true;
}


void AACDecoder_FDK::CloseDecoder()
{
	// ADK AAC クローズ
	if (m_hDecoder != nullptr) {
		::aacDecoder_Close(m_hDecoder);
		m_hDecoder = nullptr;
	}
}


bool AACDecoder_FDK::DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr) {
		return false;
	}

	// 初回フレーム解析
	if (pFrame->GetChannelConfig() != m_LastChannelConfig) {
		// チャンネル設定が変化した、デコーダリセット
		LIBISDB_TRACE(
			LIBISDB_STR("AACDecoder_FDK::DecodeFrame() Channel config changed {} -> {}\n"),
			m_LastChannelConfig,
			pFrame->GetChannelConfig());
		if (!ResetDecoder())
			return false;

		m_LastChannelConfig = pFrame->GetChannelConfig();
	}

	// デコード
	bool OK = false;
	UCHAR *p = const_cast<UCHAR *>(pFrame->GetData());
	UINT Avail = static_cast<UINT>(pFrame->GetSize());

	while (Avail > 0) {
		const UINT Size = Avail;
		AAC_DECODER_ERROR Err = ::aacDecoder_Fill(m_hDecoder, &p, &Size, &Avail);
		if (Err != AAC_DEC_OK) {
			LIBISDB_TRACE(
				LIBISDB_STR("aacDecoder_Fill() error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));
			break;
		}
		p += Size - Avail;

		Err = ::aacDecoder_DecodeFrame(
			m_hDecoder,
			reinterpret_cast<INT_PCM *>(m_PCMBuffer.GetBuffer()),
			static_cast<INT>(m_PCMBuffer.GetBufferSize() / sizeof(int16_t)),
			m_DecodeError ? AACDEC_INTR : 0);
		if (Err == AAC_DEC_TRANSPORT_SYNC_ERROR || Err == AAC_DEC_NOT_ENOUGH_BITS)
			continue;

		if (Err == AAC_DEC_OK) {
			const ::CStreamInfo *pStreamInfo = ::aacDecoder_GetStreamInfo(m_hDecoder);

			m_AudioInfo.Frequency = pStreamInfo->sampleRate;
			m_AudioInfo.ChannelCount = pStreamInfo->numChannels;
			m_AudioInfo.OriginalChannelCount = pStreamInfo->numChannels;
			m_AudioInfo.DualMono = (pStreamInfo->numChannels == 2) && (m_LastChannelConfig == 0);

			Info->pData = m_PCMBuffer.GetBuffer();
			Info->SampleCount = pStreamInfo->frameSize;
			Info->Info = m_AudioInfo;
			Info->Discontinuity = m_DecodeError;

			OK = true;
			break;
		} else {
			// エラー発生
			LIBISDB_TRACE(
				LIBISDB_STR("aacDecoder_DecodeFrame() error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));

			// リセットする
			//ResetDecoder();
		}
	}

	return OK;
}


namespace
{

/** ADTS vs LATM/LOAS: chained frames, or an exact single frame at offset 0; a stray sync pair cannot flip the mode. */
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


bool AACDecoder_FDK::OnADTSParseFailure(const uint8_t *pData, size_t DataSize)
{
	bool HasADTS = false;
	bool HasLOAS = false;

	DetectAACTransportFormat(pData, DataSize, &HasADTS, &HasLOAS);
	if (HasLOAS && !HasADTS) {
		LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::OnADTSParseFailure auto-switching ADTS -> LOAS\n"));
		m_LATMMode = true;
		if (!OpenDecoder())
			return false;
		return true;
	}

	return false;
}


bool AACDecoder_FDK::DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr || pDataSize == nullptr)
		return false;

	// DecodeStream() runs only in LATM mode, so it can correct only LATM -> ADTS (the reverse is OnADTSParseFailure()).
	// Probe before the first decoded frame and after repeated sync errors.
	if (pData != nullptr && *pDataSize >= 7 && (!m_HasDecodedFrame || m_SyncErrorCount >= 6)) {
		bool HasADTS = false;
		bool HasLOAS = false;
		DetectAACTransportFormat(pData, *pDataSize, &HasADTS, &HasLOAS);
		if (HasADTS && !HasLOAS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::DecodeStream auto-switching LOAS -> ADTS\n"));
			m_LATMMode = false;
			if (!OpenDecoder())
				return false;
		}
	}

	if (pData != nullptr && *pDataSize > 0) {
		UCHAR *p = const_cast<UCHAR *>(pData);
		UINT Avail = static_cast<UINT>(*pDataSize);
		const UINT InSize = Avail;

		const AAC_DECODER_ERROR FillErr = ::aacDecoder_Fill(m_hDecoder, &p, &InSize, &Avail);
		if (FillErr != AAC_DEC_OK) {
			LIBISDB_TRACE(
				LIBISDB_STR("AACDecoder_FDK::DecodeStream aacDecoder_Fill() error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(FillErr));
		}
		*pDataSize = InSize - Avail;
	} else {
		*pDataSize = 0;
	}

	// One frame per call; the filter calls again with null to drain frames FDK still holds.
	for (int Retry = 0; Retry < 32; ++Retry) {
		UINT FreeBytesBefore = 0;
		::aacDecoder_GetFreeBytes(m_hDecoder, &FreeBytesBefore);

		AAC_DECODER_ERROR Err = ::aacDecoder_DecodeFrame(
			m_hDecoder,
			reinterpret_cast<INT_PCM *>(m_PCMBuffer.GetBuffer()),
			static_cast<INT>(m_PCMBuffer.GetBufferSize() / sizeof(int16_t)),
			0);

		if (Err == AAC_DEC_NOT_ENOUGH_BITS) {
			Info->SampleCount = 0;
			return true;
		}

		if (Err == AAC_DEC_OK) {
			const ::CStreamInfo *pStreamInfo = ::aacDecoder_GetStreamInfo(m_hDecoder);
			if (pStreamInfo == nullptr || pStreamInfo->sampleRate <= 0 || pStreamInfo->frameSize <= 0
					|| pStreamInfo->numChannels <= 0) {
				continue;
			}

			int OutChannels = pStreamInfo->numChannels;

			if (OutChannels != 1 && OutChannels != 2 && OutChannels != 6) {
				::aacDecoder_SetParam(m_hDecoder, AAC_PCM_MAX_OUTPUT_CHANNELS, 2);
				int16_t *pPCM = reinterpret_cast<int16_t *>(m_PCMBuffer.GetBuffer());
				const int FrameSize = pStreamInfo->frameSize;
				for (int i = 0; i < FrameSize; ++i) {
					const int16_t L = pPCM[i * OutChannels + 0];
					const int16_t R = (OutChannels >= 2) ? pPCM[i * OutChannels + 1] : L;
					pPCM[i * 2 + 0] = L;
					pPCM[i * 2 + 1] = R;
				}
				OutChannels = 2;
			}

			m_AudioInfo.Frequency = pStreamInfo->sampleRate;
			m_AudioInfo.ChannelCount = static_cast<uint8_t>(OutChannels);
			m_AudioInfo.OriginalChannelCount =
				(pStreamInfo->channelConfig > 0 && pStreamInfo->channelConfig <= 6)
					? static_cast<uint8_t>(pStreamInfo->channelConfig)
					: static_cast<uint8_t>(OutChannels);
			m_AudioInfo.DualMono = (OutChannels == 2) && (pStreamInfo->channelConfig == 0);

			Info->pData = m_PCMBuffer.GetBuffer();
			Info->SampleCount = pStreamInfo->frameSize;
			Info->Info = m_AudioInfo;
			Info->Discontinuity = m_DecodeError;
			m_DecodeError = false;
			m_HasDecodedFrame = true;
			m_SyncErrorCount = 0;

			return true;
		}

		UINT FreeBytesAfter = 0;
		::aacDecoder_GetFreeBytes(m_hDecoder, &FreeBytesAfter);

		if (Err == AAC_DEC_TRANSPORT_SYNC_ERROR || IS_DECODE_ERROR(Err)) {
			++m_SyncErrorCount;
			if (FreeBytesAfter > FreeBytesBefore)
				continue;
			Info->SampleCount = 0;
			return true;
		}

		LIBISDB_TRACE(
			LIBISDB_STR("AACDecoder_FDK::DecodeStream aacDecoder_DecodeFrame() fatal error {:#X}\n"),
			static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));
		Info->SampleCount = 0;
		return false;
	}

	Info->SampleCount = 0;
	return true;
}


#endif // LIBISDB_HAS_FDK_AAC


} // namespace LibISDB::DirectShow
