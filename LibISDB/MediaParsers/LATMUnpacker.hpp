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
 @file   LATMUnpacker.hpp
 @brief  LATM/LOAS unpacker (ISO/IEC 14496-3 AudioSyncStream / AudioMuxElement)
*/


#ifndef LIBISDB_LATM_UNPACKER_H
#define LIBISDB_LATM_UNPACKER_H


#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>


namespace LibISDB
{

	class LATMUnpacker
	{
	public:
		enum class EventType {
			Config,
			AACFrame,
		};

		struct Event {
			EventType Type = EventType::AACFrame;
			std::vector<uint8_t> Data;
		};

		struct StreamConfig {
			bool Valid = false;
			uint8_t AudioObjectType = 0;
			uint32_t SampleRate = 0;
			uint8_t ChannelConfig = 0;
			bool SBR = false;
			bool PS = false;
			uint32_t ExtensionSampleRate = 0;
			size_t ConfigBits = 0;
		};

		LATMUnpacker();

		void Reset();
		bool Feed(const uint8_t *pData, size_t Size);
		bool PopEvent(Event *pEvent);
		void DiscardEvents() noexcept;

		bool IsUnsupported() const noexcept { return m_Unsupported; }
		const char * GetError() const noexcept { return m_Error.c_str(); }
		const StreamConfig & GetStreamConfig() const noexcept { return m_Config; }
		bool HasPendingFrame() const noexcept;

		uint64_t GetResyncBytes() const noexcept { return m_ResyncBytes; }
		uint32_t GetConfigEvents() const noexcept { return m_ConfigEvents; }
		uint32_t GetFrameEvents() const noexcept { return m_FrameEvents; }
		uint32_t GetNoConfigFrames() const noexcept { return m_NoConfigFrames; }
		uint32_t GetMalformedFrames() const noexcept { return m_MalformedFrames; }
		uint32_t GetUnsupportedLogs() const noexcept { return m_UnsupportedLogs; }
		uint64_t GetParsedFrames() const noexcept { return m_ParsedFrames; }

	private:
		static constexpr size_t MAX_LOAS_FRAME_SIZE = 3 + 0x1FFF;
		static constexpr size_t MAX_BUFFER_SIZE = MAX_LOAS_FRAME_SIZE + 2;
		static constexpr int UNSUPPORTED_FORM_HITS = 3;

		bool ParseAudioMuxElement(const uint8_t *pData, size_t Size);
		void NoteUnsupported(const char *pReason);
		bool SetUnsupported(const char *pReason);
		void ParseAvailable();
		void DropFront(size_t Size);
		void LimitEvents();

		std::vector<uint8_t> m_Buffer;
		std::deque<Event> m_Events;
		std::vector<uint8_t> m_ConfigData;
		StreamConfig m_Config;
		bool m_HasConfig = false;
		bool m_Unsupported = false;
		std::string m_Error;
		std::string m_PendingReason;
		int m_UnsupportedHits = 0;
		uint64_t m_ResyncBytes = 0;
		uint32_t m_ConfigEvents = 0;
		uint32_t m_FrameEvents = 0;
		uint32_t m_NoConfigFrames = 0;
		uint32_t m_MalformedFrames = 0;
		uint32_t m_UnsupportedLogs = 0;
		uint64_t m_ParsedFrames = 0;
	};

} // namespace LibISDB


#endif // ifndef LIBISDB_LATM_UNPACKER_H
