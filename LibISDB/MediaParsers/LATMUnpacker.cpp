/*
  LibISDB
  Copyright(c) 2017-2020 DBCTRADO
  Copyright (C) 2026 PBCNX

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

/**
 @file   LATMUnpacker.cpp
 @brief  LATM/LOAS unpacker (ISO/IEC 14496-3 AudioSyncStream / AudioMuxElement)
*/


#include "../LibISDBPrivate.hpp"
#include "LATMUnpacker.hpp"
#include "../Base/DebugDef.hpp"

#include <algorithm>


namespace LibISDB
{

namespace
{

	class BitReader
	{
	public:
		BitReader(const uint8_t *pData, size_t BitSize)
			: m_pData(pData)
			, m_BitSize(BitSize)
			, m_Limit(BitSize)
			, m_BitPos(0)
			, m_Overrun(false)
		{
		}

		size_t GetPos() const noexcept { return m_BitPos; }
		size_t GetLimit() const noexcept { return m_Limit; }
		size_t GetRemaining() const noexcept { return m_BitPos < m_Limit ? m_Limit - m_BitPos : 0; }
		bool IsOverrun() const noexcept { return m_Overrun; }
		void SetLimit(size_t Limit) noexcept { m_Limit = Limit < m_BitSize ? Limit : m_BitSize; }

		bool PeekBits(size_t Bits, uint32_t *pValue) const noexcept
		{
			if (Bits > 32 || m_BitPos + Bits > m_Limit)
				return false;
			uint32_t Value = 0;
			size_t Pos = m_BitPos;
			for (size_t i = 0; i < Bits; i++) {
				Value = (Value << 1) | ((m_pData[Pos >> 3] >> (7 - (Pos & 7))) & 1);
				Pos++;
			}
			*pValue = Value;
			return true;
		}

		bool GetBits(size_t Bits, uint32_t *pValue) noexcept
		{
			if (!PeekBits(Bits, pValue)) {
				m_Overrun = true;
				*pValue = 0;
				return false;
			}
			m_BitPos += Bits;
			return true;
		}

		bool Skip(size_t Bits) noexcept
		{
			if (m_BitPos + Bits > m_Limit) {
				m_Overrun = true;
				return false;
			}
			m_BitPos += Bits;
			return true;
		}

	private:
		const uint8_t *m_pData;
		size_t m_BitSize;
		size_t m_Limit;
		size_t m_BitPos;
		bool m_Overrun;
	};

	const uint32_t SampleRateTable[] = {
		96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350
	};

	bool ReadAudioObjectType(BitReader &br, uint32_t *pType) noexcept
	{
		uint32_t Type;
		if (!br.GetBits(5, &Type))
			return false;
		if (Type == 31) {
			uint32_t Ext;
			if (!br.GetBits(6, &Ext))
				return false;
			Type = 32 + Ext;
		}
		*pType = Type;
		return true;
	}

	bool ReadSampleRate(BitReader &br, uint32_t *pRate) noexcept
	{
		uint32_t Index;
		if (!br.GetBits(4, &Index))
			return false;
		if (Index == 15) {
			uint32_t Rate;
			if (!br.GetBits(24, &Rate))
				return false;
			*pRate = Rate;
			return true;
		}
		if (Index >= sizeof(SampleRateTable) / sizeof(SampleRateTable[0]))
			return false;
		*pRate = SampleRateTable[Index];
		return true;
	}

	bool SkipProgramConfigElement(BitReader &br) noexcept
	{
		uint32_t Front, Side, Back, Lfe, Assoc, Cc, Flag;
		if (!br.Skip(4 + 2 + 4))
			return false;
		if (!br.GetBits(4, &Front) || !br.GetBits(4, &Side) || !br.GetBits(4, &Back)
				|| !br.GetBits(2, &Lfe) || !br.GetBits(3, &Assoc) || !br.GetBits(4, &Cc))
			return false;
		if (!br.GetBits(1, &Flag))
			return false;
		if (Flag && !br.Skip(4))
			return false;
		if (!br.GetBits(1, &Flag))
			return false;
		if (Flag && !br.Skip(4))
			return false;
		if (!br.GetBits(1, &Flag))
			return false;
		if (Flag && !br.Skip(2 + 1))
			return false;
		const size_t ElementBits = (static_cast<size_t>(Front) + Side + Back) * 5
			+ static_cast<size_t>(Lfe) * 4 + static_cast<size_t>(Assoc) * 4
			+ static_cast<size_t>(Cc) * 5;
		if (!br.Skip(ElementBits))
			return false;
		const size_t Align = (8 - (br.GetPos() & 7)) & 7;
		if (!br.Skip(Align))
			return false;
		uint32_t CommentBytes;
		if (!br.GetBits(8, &CommentBytes))
			return false;
		return br.Skip(static_cast<size_t>(CommentBytes) * 8);
	}

	std::vector<uint8_t> ExtractBits(const uint8_t *pData, size_t StartBit, size_t BitCount)
	{
		std::vector<uint8_t> Bytes((BitCount + 7) / 8, 0);
		for (size_t i = 0; i < BitCount; i++) {
			const size_t Pos = StartBit + i;
			if ((pData[Pos >> 3] >> (7 - (Pos & 7))) & 1)
				Bytes[i >> 3] |= static_cast<uint8_t>(1U << (7 - (i & 7)));
		}
		return Bytes;
	}

	bool ReadLatmValue(BitReader &br, uint32_t *pValue) noexcept
	{
		uint32_t ByteCount;
		if (!br.GetBits(2, &ByteCount))
			return false;
		uint32_t Value = 0;
		for (uint32_t i = 0; i <= ByteCount; i++) {
			uint32_t Byte;
			if (!br.GetBits(8, &Byte))
				return false;
			Value = (Value << 8) | Byte;
		}
		*pValue = Value;
		return true;
	}

} // namespace


LATMUnpacker::LATMUnpacker()
{
	m_Buffer.reserve(MAX_BUFFER_SIZE);
}


void LATMUnpacker::Reset()
{
	m_Buffer.clear();
	m_Events.clear();
	m_ConfigData.clear();
	m_Config = StreamConfig();
	m_HasConfig = false;
	m_Unsupported = false;
	m_Error.clear();
	m_PendingReason.clear();
	m_UnsupportedHits = 0;
	m_ResyncBytes = 0;
	m_ConfigEvents = 0;
	m_FrameEvents = 0;
	m_NoConfigFrames = 0;
	m_MalformedFrames = 0;
	m_UnsupportedLogs = 0;
	m_ParsedFrames = 0;
}


bool LATMUnpacker::Feed(const uint8_t *pData, size_t Size)
{
	if (pData == nullptr || Size == 0)
		return true;

	size_t Pos = 0;
	while (Pos < Size) {
		size_t Space = MAX_BUFFER_SIZE - m_Buffer.size();
		if (Space == 0) {
			DropFront(1);
			m_ResyncBytes++;
			continue;
		}
		const size_t Count = std::min(Size - Pos, Space);
		m_Buffer.insert(m_Buffer.end(), pData + Pos, pData + Pos + Count);
		Pos += Count;
		ParseAvailable();
	}

	return true;
}


bool LATMUnpacker::PopEvent(Event *pEvent)
{
	if (pEvent == nullptr || m_Events.empty())
		return false;
	*pEvent = std::move(m_Events.front());
	m_Events.pop_front();
	return true;
}


void LATMUnpacker::DiscardEvents() noexcept
{
	m_Events.clear();
}


// A reader takes at most 64 events for each input sample, so the queue needs a limit.
// Drop the oldest sound, but never the configuration that the next frame needs.
void LATMUnpacker::LimitEvents()
{
	constexpr size_t MAX_QUEUED_EVENTS = 128;
	while (m_Events.size() > MAX_QUEUED_EVENTS) {
		if (m_Events[0].Type == EventType::Config && m_Events[1].Type == EventType::AACFrame)
			m_Events.erase(m_Events.begin() + 1);
		else
			m_Events.pop_front();
	}
}


bool LATMUnpacker::SetUnsupported(const char *pReason)
{
	if (!m_Unsupported) {
		m_Unsupported = true;
		m_Error = pReason;
		m_UnsupportedLogs++;
		LIBISDB_TRACE(LIBISDB_STR("LATM: unsupported stream form: {}\n"), m_Error.c_str());
	}
	return false;
}


void LATMUnpacker::NoteUnsupported(const char *pReason)
{
	if (m_Unsupported)
		return;
	if (m_PendingReason != pReason) {
		m_PendingReason = pReason;
		m_UnsupportedHits = 0;
	}
	if (++m_UnsupportedHits >= UNSUPPORTED_FORM_HITS)
		SetUnsupported(pReason);
}


void LATMUnpacker::DropFront(size_t Size)
{
	if (Size > m_Buffer.size())
		Size = m_Buffer.size();
	m_Buffer.erase(m_Buffer.begin(), m_Buffer.begin() + Size);
}


bool LATMUnpacker::HasPendingFrame() const noexcept
{
	if (m_Unsupported || m_Buffer.size() < 3)
		return false;
	if (m_Buffer[0] != 0x56 || (m_Buffer[1] & 0xE0) != 0xE0)
		return false;
	const size_t MuxLength = (static_cast<size_t>(m_Buffer[1] & 0x1F) << 8) | m_Buffer[2];
	return MuxLength >= 6 && m_Buffer.size() >= MuxLength + 3;
}


void LATMUnpacker::ParseAvailable()
{
	for (;;) {
		if (m_Buffer.size() < 3)
			return;

		size_t SyncPos = 0;
		while (SyncPos + 1 < m_Buffer.size()
				&& !(m_Buffer[SyncPos] == 0x56 && (m_Buffer[SyncPos + 1] & 0xE0) == 0xE0))
			SyncPos++;
		if (SyncPos + 1 >= m_Buffer.size()) {
			if (m_Buffer.size() > 1) {
				const size_t Drop = m_Buffer.size() - 1;
				DropFront(Drop);
				m_ResyncBytes += Drop;
			}
			return;
		}
		if (SyncPos > 0) {
			DropFront(SyncPos);
			m_ResyncBytes += SyncPos;
		}
		if (m_Buffer.size() < 3)
			return;

		const size_t MuxLength = (static_cast<size_t>(m_Buffer[1] & 0x1F) << 8) | m_Buffer[2];
		if (MuxLength == 0 || MuxLength + 3 > MAX_LOAS_FRAME_SIZE) {
			DropFront(1);
			m_ResyncBytes++;
			continue;
		}
		if (m_Buffer.size() < MuxLength + 5)
			return;
		if (m_Buffer[MuxLength + 3] != 0x56
				|| (m_Buffer[MuxLength + 4] & 0xE0) != 0xE0) {
			DropFront(1);
			m_ResyncBytes++;
			continue;
		}

		m_ParsedFrames++;
		ParseAudioMuxElement(m_Buffer.data() + 3, MuxLength);
		DropFront(MuxLength + 3);
	}
}


bool LATMUnpacker::ParseAudioMuxElement(const uint8_t *pData, size_t Size)
{
	BitReader br(pData, Size * 8);
	uint32_t Value;
	if (!br.GetBits(1, &Value)) {
		m_MalformedFrames++;
		return true;
	}
	const bool UseSameConfig = Value != 0;

	if (m_Unsupported && UseSameConfig)
		return true;

	if (!UseSameConfig) {
		uint32_t AudioMuxVersion;
		if (!br.GetBits(1, &AudioMuxVersion)) {
			m_MalformedFrames++;
			return true;
		}
		uint32_t AudioMuxVersionA = 0;
		if (AudioMuxVersion) {
			if (!br.GetBits(1, &AudioMuxVersionA)) {
				m_MalformedFrames++;
				return true;
			}
		}
		if (AudioMuxVersionA != 0)
		{
			NoteUnsupported("audioMuxVersionA > 0");
			return true;
		}

		if (AudioMuxVersion) {
			uint32_t Tara;
			if (!ReadLatmValue(br, &Tara)) {
				m_MalformedFrames++;
				return true;
			}
		}

		uint32_t AllStreamsSameTimeFraming;
		if (!br.GetBits(1, &AllStreamsSameTimeFraming)) {
			m_MalformedFrames++;
			return true;
		}
		if (!AllStreamsSameTimeFraming)
		{
			NoteUnsupported("allStreamsSameTimeFraming = 0");
			return true;
		}

		uint32_t NumSubFrames;
		if (!br.GetBits(6, &NumSubFrames)) {
			m_MalformedFrames++;
			return true;
		}
		if (NumSubFrames != 0)
		{
			NoteUnsupported("multiple subframes");
			return true;
		}

		uint32_t NumProgram;
		if (!br.GetBits(4, &NumProgram)) {
			m_MalformedFrames++;
			return true;
		}
		if (NumProgram != 0)
		{
			NoteUnsupported("multiple programs");
			return true;
		}

		uint32_t NumLayer;
		if (!br.GetBits(3, &NumLayer)) {
			m_MalformedFrames++;
			return true;
		}
		if (NumLayer != 0)
		{
			NoteUnsupported("multiple layers");
			return true;
		}

		size_t AscLengthBits = 0;
		if (AudioMuxVersion) {
			uint32_t Len;
			if (!ReadLatmValue(br, &Len)) {
				m_MalformedFrames++;
				return true;
			}
			AscLengthBits = Len;
		}

		const size_t AscStartBit = br.GetPos();
		const size_t OldLimit = br.GetLimit();
		size_t AscParseBits = 0;
		if (AudioMuxVersion) {
			if (AscLengthBits == 0 || AscLengthBits > br.GetRemaining()) {
				m_MalformedFrames++;
				return true;
			}
			br.SetLimit(AscStartBit + AscLengthBits);
			AscParseBits = AscLengthBits;
		}

		StreamConfig NewConfig;
		uint32_t AudioObjectType;
		if (!ReadAudioObjectType(br, &AudioObjectType)) {
			m_MalformedFrames++;
			return true;
		}
		uint32_t SampleRate;
		if (!ReadSampleRate(br, &SampleRate)) {
			m_MalformedFrames++;
			return true;
		}
		NewConfig.SampleRate = SampleRate;
		uint32_t ChannelConfig;
		if (!br.GetBits(4, &ChannelConfig)) {
			m_MalformedFrames++;
			return true;
		}
		NewConfig.ChannelConfig = static_cast<uint8_t>(ChannelConfig);
		if (AudioObjectType == 5 || AudioObjectType == 29) {
			NewConfig.SBR = true;
			NewConfig.PS = AudioObjectType == 29;
			uint32_t ExtRate;
			if (!ReadSampleRate(br, &ExtRate)) {
				m_MalformedFrames++;
				return true;
			}
			NewConfig.ExtensionSampleRate = ExtRate;
			NewConfig.SampleRate = ExtRate;
			if (!ReadAudioObjectType(br, &AudioObjectType)) {
				m_MalformedFrames++;
				return true;
			}
			if (AudioObjectType == 22 && !br.Skip(4)) {
				m_MalformedFrames++;
				return true;
			}
		}

		if (AudioObjectType < 1 || AudioObjectType > 4)
		{
			NoteUnsupported("audio object type not supported (need AAC Main/LC/SSR/LTP)");
			return true;
		}

		uint32_t FrameLengthFlag, DependsOnCoreCoder, ExtensionFlag;
		if (!br.GetBits(1, &FrameLengthFlag) || !br.GetBits(1, &DependsOnCoreCoder)) {
			m_MalformedFrames++;
			return true;
		}
		if (DependsOnCoreCoder && !br.Skip(14)) {
			m_MalformedFrames++;
			return true;
		}
		if (!br.GetBits(1, &ExtensionFlag)) {
			m_MalformedFrames++;
			return true;
		}
		if (ChannelConfig == 0 && !SkipProgramConfigElement(br)) {
			m_MalformedFrames++;
			return true;
		}
		if (ExtensionFlag) {
			if (!br.Skip(1)) {
				m_MalformedFrames++;
				return true;
			}
		}

		if (!NewConfig.SBR) {
			uint32_t Peek;
			if (br.GetRemaining() >= 16 && br.PeekBits(11, &Peek) && Peek == 0x2B7) {
				if (!br.Skip(11)) {
					m_MalformedFrames++;
					return true;
				}
				uint32_t ExtType;
				if (!ReadAudioObjectType(br, &ExtType))
				{
					NoteUnsupported("truncated SBR sync extension");
					return true;
				}
				if (ExtType != 5)
				{
					NoteUnsupported("unsupported sync extension object type");
					return true;
				}
				uint32_t SbrPresent;
				if (!br.GetBits(1, &SbrPresent)) {
					m_MalformedFrames++;
					return true;
				}
				if (SbrPresent) {
					uint32_t ExtRate;
					if (!ReadSampleRate(br, &ExtRate)) {
						m_MalformedFrames++;
						return true;
					}
					NewConfig.SBR = true;
					NewConfig.ExtensionSampleRate = ExtRate;
					NewConfig.SampleRate = ExtRate;
					if (br.GetRemaining() >= 12 && br.PeekBits(11, &Peek) && Peek == 0x548) {
						if (!br.Skip(11)) {
							m_MalformedFrames++;
							return true;
						}
						uint32_t PsPresent;
						if (!br.GetBits(1, &PsPresent)) {
							m_MalformedFrames++;
							return true;
						}
						NewConfig.PS = PsPresent != 0;
					}
				}
			}
		}

		size_t AscBits;
		if (AudioMuxVersion) {
			br.Skip(AscLengthBits - (br.GetPos() - AscStartBit));
			AscBits = AscLengthBits;
		} else {
			AscBits = br.GetPos() - AscStartBit;
		}
		br.SetLimit(OldLimit);
		if (br.IsOverrun()) {
			m_MalformedFrames++;
			return true;
		}
		NewConfig.ConfigBits = AscBits;
		NewConfig.AudioObjectType = static_cast<uint8_t>(AudioObjectType);

		uint32_t FrameLengthType;
		if (!br.GetBits(3, &FrameLengthType)) {
			m_MalformedFrames++;
			return true;
		}
		if (FrameLengthType != 0)
		{
			NoteUnsupported("frameLengthType other than variable length");
			return true;
		}
		if (!br.Skip(8)) {
			m_MalformedFrames++;
			return true;
		}
		uint32_t OtherDataPresent;
		if (!br.GetBits(1, &OtherDataPresent)) {
			m_MalformedFrames++;
			return true;
		}
		if (OtherDataPresent) {
			if (AudioMuxVersion) {
				uint32_t OtherBits;
				if (!ReadLatmValue(br, &OtherBits)) {
					m_MalformedFrames++;
					return true;
				}
			} else {
				uint32_t Esc;
				do {
					if (!br.GetBits(1, &Esc)) {
						m_MalformedFrames++;
						return true;
					}
					if (!br.Skip(8)) {
						m_MalformedFrames++;
						return true;
					}
				} while (Esc);
			}
		}
		uint32_t CrcCheckPresent;
		if (!br.GetBits(1, &CrcCheckPresent)) {
			m_MalformedFrames++;
			return true;
		}
		if (CrcCheckPresent && !br.Skip(8)) {
			m_MalformedFrames++;
			return true;
		}

		const std::vector<uint8_t> NewConfigData = ExtractBits(pData, AscStartBit, AscBits);

		m_PendingReason.clear();
		m_UnsupportedHits = 0;
		m_Unsupported = false;
		m_Error.clear();
		if (!m_HasConfig || NewConfigData != m_ConfigData) {
			m_ConfigData = NewConfigData;
			Event ConfigEvent;
			ConfigEvent.Type = EventType::Config;
			ConfigEvent.Data = NewConfigData;
			m_Events.push_back(std::move(ConfigEvent));
			m_ConfigEvents++;
			LimitEvents();
		}
		m_Config = NewConfig;
		m_Config.Valid = true;
		m_HasConfig = true;
	}

	if (m_Unsupported)
		return true;

	if (!m_HasConfig) {
		m_NoConfigFrames++;
		return true;
	}

	uint32_t MuxSlotLength = 0;
	for (;;) {
		uint32_t LengthByte;
		if (!br.GetBits(8, &LengthByte)) {
			m_MalformedFrames++;
			return true;
		}
		MuxSlotLength += LengthByte;
		if (MuxSlotLength > MAX_LOAS_FRAME_SIZE) {
			m_MalformedFrames++;
			return true;
		}
		if (LengthByte != 255)
			break;
	}
	if (MuxSlotLength == 0 || br.GetRemaining() < static_cast<size_t>(MuxSlotLength) * 8) {
		m_MalformedFrames++;
		return true;
	}

	Event FrameEvent;
	FrameEvent.Type = EventType::AACFrame;
	FrameEvent.Data.resize(MuxSlotLength);
	for (uint32_t i = 0; i < MuxSlotLength; i++) {
		uint32_t Byte;
		if (!br.GetBits(8, &Byte)) {
			m_MalformedFrames++;
			return true;
		}
		FrameEvent.Data[i] = static_cast<uint8_t>(Byte);
	}
	m_Events.push_back(std::move(FrameEvent));
	m_FrameEvents++;
	LimitEvents();

	return true;
}


} // namespace LibISDB
