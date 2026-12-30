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
// Channel-change keyframe gating based on the fix in TVTest-ISDBTb-Internacional by sbstian1 (GPL-2.0-or-later). See NOTICE.

/**
 @file   H264ParserFilter.cpp
 @brief  H.264 解析フィルタ
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "../../../../LibISDBWindows.hpp"
#include "H264ParserFilter.hpp"
#include "../DirectShowUtilities.hpp"
#include "../../../../Base/DebugDef.hpp"


namespace LibISDB::DirectShow
{


namespace
{

/*
	タイムスタンプ調整の処理内容はワンセグ仕様前提なので、
	それ以外の場合は問題が出ると思います。
*/

// REFERENCE_TIMEの一秒
constexpr REFERENCE_TIME REFERENCE_TIME_SECOND = 10000000LL;

// フレームレート
constexpr int FRAME_RATE_NUM      = 30000;
constexpr int FRAME_RATE_FACTOR   = 1001;
constexpr int FRAME_RATE_1SEG_NUM = 15000;

// バッファサイズ
constexpr long SAMPLE_BUFFER_SIZE = 0x800000L; // 8MiB

constexpr DWORD INITIAL_BITRATE = 32000000;
constexpr int INITIAL_WIDTH  = 1920;
constexpr int INITIAL_HEIGHT = 1080;

constexpr REFERENCE_TIME MAX_SAMPLE_TIME_DIFF   = REFERENCE_TIME_SECOND * 3LL;
constexpr REFERENCE_TIME MAX_SAMPLE_TIME_JITTER = REFERENCE_TIME_SECOND / 4LL;

// フレームの表示時間を算出
constexpr REFERENCE_TIME CalcFrameTime(LONGLONG Frames, bool OneSeg = false) {
	return Frames * REFERENCE_TIME_SECOND * FRAME_RATE_FACTOR / (OneSeg ? FRAME_RATE_1SEG_NUM : FRAME_RATE_NUM);
}

void ScanH264EntryPoint(
	const uint8_t *pData, size_t Size,
	bool *pHasSPS, bool *pHasPPS, bool *pHasIDR, bool *pHasRecoverySEI,
	size_t *pSPSOffset, size_t *pEntryOffset) noexcept
{
	*pHasSPS = false;
	*pHasPPS = false;
	*pHasIDR = false;
	*pHasRecoverySEI = false;
	*pSPSOffset = SIZE_MAX;
	*pEntryOffset = 0;

	if (pData == nullptr || Size < 4)
		return;

	size_t LastAUDOffset = SIZE_MAX;
	size_t i = 0;
	while (i + 3 < Size) {
		if (pData[i] == 0x00 && pData[i + 1] == 0x00 && pData[i + 2] == 0x01) {
			const size_t StartCodePos = i;
			const size_t NalPos = i + 3;
			const uint8_t NalType = pData[NalPos] & 0x1F;
			if (NalType == 9) {
				LastAUDOffset = StartCodePos;
			} else if (NalType == 7) {
				*pHasSPS = true;
				if (*pSPSOffset == SIZE_MAX) {
					*pSPSOffset = StartCodePos;
					size_t Entry = (LastAUDOffset != SIZE_MAX && StartCodePos > LastAUDOffset && (StartCodePos - LastAUDOffset) <= 16)
						? LastAUDOffset
						: StartCodePos;
					if (Entry > 0 && pData[Entry - 1] == 0x00)
						Entry--;
					*pEntryOffset = Entry;
				}
			} else if (NalType == 8) {
				*pHasPPS = true;
			} else if (NalType == 5) {
				*pHasIDR = true;
			} else if (NalType == 6) {
				size_t p = NalPos + 1;
				while (p < Size) {
					if (pData[p] == 0x80)
						break;
					if (p + 2 < Size && pData[p] == 0x00 && pData[p + 1] == 0x00
							&& (pData[p + 2] == 0x01 || pData[p + 2] == 0x00))
						break;
					unsigned int PayloadType = 0;
					while (p < Size && pData[p] == 0xFF) {
						PayloadType += 255;
						p++;
					}
					if (p >= Size)
						break;
					PayloadType += pData[p++];

					unsigned int PayloadSize = 0;
					while (p < Size && pData[p] == 0xFF) {
						PayloadSize += 255;
						p++;
					}
					if (p >= Size)
						break;
					PayloadSize += pData[p++];

					if (PayloadType == 6) {
						*pHasRecoverySEI = true;
						break;
					}
					if (PayloadSize > Size - p)
						break;
					p += PayloadSize;
				}
			}
			i = NalPos + 1;
		} else {
			i++;
		}
	}
}

} // namespace


H264ParserFilter::H264ParserFilter(LPUNKNOWN pUnk, HRESULT *phr)
	: CTransformFilter(TEXT("H264 Parser Filter"), pUnk, __uuidof(H264ParserFilter))
	, m_H264Parser(this)
	, m_AdjustTime(false)
	, m_AdjustFrameRate(false)
	, m_Adjust1Seg(false)
	, m_PrevTime(-1)
	, m_SampleCount(0)
	, m_ChangeSize(false)
	, m_Discontinuity(true)
	, m_WaitForKeyFrame(true)
	, m_SeenSPS(false)
	, m_SeenPPS(false)
	, m_HasDeliveredVideo(false)
	, m_ForceMediaTypeOnKeyFrame(false)
	, m_DroppedSamples(0)
{
	LIBISDB_TRACE(LIBISDB_STR("H264ParserFilter::H264ParserFilter() {}\n"), static_cast<void *>(this));

	m_MediaType.InitMediaType();
	m_MediaType.SetType(&MEDIATYPE_Video);
	m_MediaType.SetSubtype(&MEDIASUBTYPE_H264);
	m_MediaType.SetTemporalCompression(TRUE);
	m_MediaType.SetSampleSize(0);
	m_MediaType.SetFormatType(&FORMAT_VideoInfo);
	VIDEOINFOHEADER *pvih = reinterpret_cast<VIDEOINFOHEADER *>(
		m_MediaType.AllocFormatBuffer(sizeof(VIDEOINFOHEADER)));
	if (!pvih) {
		*phr = E_OUTOFMEMORY;
		return;
	}
	::ZeroMemory(pvih, sizeof(VIDEOINFOHEADER));
	pvih->dwBitRate = INITIAL_BITRATE;
	pvih->AvgTimePerFrame = CalcFrameTime(1);
	pvih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	pvih->bmiHeader.biWidth = INITIAL_WIDTH;
	pvih->bmiHeader.biHeight = INITIAL_HEIGHT;
	pvih->bmiHeader.biCompression = MAKEFOURCC('h','2','6','4');

	*phr = S_OK;
}


H264ParserFilter::~H264ParserFilter(void)
{
	LIBISDB_TRACE(LIBISDB_STR("H264ParserFilter::~H264ParserFilter()\n"));

	ClearSampleDataQueue(&m_SampleQueue);
}


IBaseFilter* WINAPI H264ParserFilter::CreateInstance(LPUNKNOWN pUnk, HRESULT *phr)
{
	// インスタンスを作成する
	H264ParserFilter *pNewFilter = new H264ParserFilter(pUnk, phr);
	if (FAILED(*phr)) {
		delete pNewFilter;
		return nullptr;
	}

	IBaseFilter *pFilter;
	*phr = pNewFilter->QueryInterface(IID_PPV_ARGS(&pFilter));
	if (FAILED(*phr)) {
		delete pNewFilter;
		return nullptr;
	}

	return pFilter;
}


HRESULT H264ParserFilter::CheckInputType(const CMediaType* mtIn)
{
	CheckPointer(mtIn, E_POINTER);

	if (*mtIn->Type() == MEDIATYPE_Video)
		return S_OK;

	return VFW_E_TYPE_NOT_ACCEPTED;
}


HRESULT H264ParserFilter::CheckTransform(const CMediaType* mtIn, const CMediaType* mtOut)
{
	CheckPointer(mtIn, E_POINTER);
	CheckPointer(mtOut, E_POINTER);

	if (*mtOut->Type() == MEDIATYPE_Video
			&& (*mtOut->Subtype() == MEDIASUBTYPE_H264
				|| *mtOut->Subtype() == MEDIASUBTYPE_h264
				|| *mtOut->Subtype() == MEDIASUBTYPE_H264_bis
				|| *mtOut->Subtype() == MEDIASUBTYPE_AVC1
				|| *mtOut->Subtype() == MEDIASUBTYPE_avc1)) {
		return S_OK;
	}

	return VFW_E_TYPE_NOT_ACCEPTED;
}


HRESULT H264ParserFilter::DecideBufferSize(IMemAllocator * pAllocator, ALLOCATOR_PROPERTIES *pprop)
{
	CheckPointer(pAllocator, E_POINTER);
	CheckPointer(pprop, E_POINTER);

	// バッファは1個あればよい
	if (pprop->cBuffers < 1)
		pprop->cBuffers = 1;

	if (pprop->cbBuffer < SAMPLE_BUFFER_SIZE)
		pprop->cbBuffer = SAMPLE_BUFFER_SIZE;

	// アロケータプロパティを設定しなおす
	ALLOCATOR_PROPERTIES Actual;
	const HRESULT hr = pAllocator->SetProperties(pprop, &Actual);
	if (FAILED(hr))
		return hr;

	// 要求を受け入れられたか判定
	if (Actual.cBuffers < pprop->cBuffers
			|| Actual.cbBuffer < pprop->cbBuffer)
		return E_FAIL;

	return S_OK;
}


HRESULT H264ParserFilter::GetMediaType(int iPosition, CMediaType *pMediaType)
{
	CheckPointer(pMediaType, E_POINTER);
	CAutoLock AutoLock(m_pLock);

	if (iPosition < 0)
		return E_INVALIDARG;
	if (iPosition > 0)
		return VFW_S_NO_MORE_ITEMS;

	*pMediaType = m_MediaType;

	return S_OK;
}


HRESULT H264ParserFilter::StartStreaming()
{
	CAutoLock Lock(&m_ParserLock);

	Reset();
	m_VideoInfo.Reset();
	m_HasDeliveredVideo = false;
	m_ForceMediaTypeOnKeyFrame = false;

	return S_OK;
}


HRESULT H264ParserFilter::StopStreaming()
{
	return S_OK;
}


HRESULT H264ParserFilter::BeginFlush()
{
	const HRESULT hr = CTransformFilter::BeginFlush();

	CAutoLock Lock(&m_ParserLock);

	Reset();
	m_VideoInfo.Reset();

	return hr;
}


HRESULT H264ParserFilter::EndFlush()
{
	{
		CAutoLock Lock(&m_ParserLock);

		Reset();
		m_VideoInfo.Reset();
		if (m_HasDeliveredVideo)
			m_ForceMediaTypeOnKeyFrame = true;
	}

	return CTransformFilter::EndFlush();
}


HRESULT H264ParserFilter::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
	{
		CAutoLock Lock(&m_ParserLock);

		m_Discontinuity = true;
		m_WaitForKeyFrame = true;
		m_SeenSPS = false;
		m_SeenPPS = false;
		m_DroppedSamples = 0;
	}

	return CTransformFilter::NewSegment(tStart, tStop, dRate);
}


HRESULT H264ParserFilter::Transform(IMediaSample *pIn, IMediaSample *pOut)
{
	// 入力データポインタを取得する
	BYTE *pInData = nullptr;
	HRESULT hr = pIn->GetPointer(&pInData);
	if (FAILED(hr))
		return hr;
	const LONG InDataSize = pIn->GetActualDataLength();

	// 出力データポインタを取得する
	BYTE *pOutData = nullptr;
	hr = pOut->GetPointer(&pOutData);
	if (FAILED(hr))
		return hr;
	pOut->SetActualDataLength(0);

	m_ChangeSize = false;
	const bool bInputDiscontinuity = (pIn->IsDiscontinuity() == S_OK);
	bool bDropSample = false;
	bool bHasSPS = false;
	bool bForceMediaType = false;
	int ProbeWidth = 0, ProbeHeight = 0;

	{
		CAutoLock Lock(&m_ParserLock);

		if (m_AdjustTime) {
			// タイムスタンプ取得
			REFERENCE_TIME StartTime, EndTime;
			hr = pIn->GetTime(&StartTime, &EndTime);
			if (hr == S_OK || hr == VFW_S_NO_STOP_TIME) {
				if (m_AdjustFrameRate) {
					if (m_PrevTime >= 0
							&& (m_PrevTime >= StartTime
								|| m_PrevTime + MAX_SAMPLE_TIME_DIFF < StartTime)) {
						LIBISDB_TRACE(LIBISDB_STR("Reset H.264 media queue\n"));
						while (!m_SampleQueue.empty()) {
							m_OutSampleQueue.push_back(m_SampleQueue.front());
							m_SampleQueue.pop_front();
						}
					} else if (!m_SampleQueue.empty()) {
						const REFERENCE_TIME Duration = StartTime - m_PrevTime;
						const size_t Frames = m_SampleQueue.size();
						REFERENCE_TIME Start, End;

						Start = m_PrevTime;
						for (size_t i = 1; i <= Frames; i++) {
							SampleData *pSampleData = m_SampleQueue.front();
							m_SampleQueue.pop_front();
							End = m_PrevTime + Duration * static_cast<REFERENCE_TIME>(i) / static_cast<REFERENCE_TIME>(Frames);
							pSampleData->SetTime(Start, End);
							Start = End;
							m_OutSampleQueue.push_back(pSampleData);
						}
					}
					m_PrevTime = StartTime;
				} else {
					bool bReset = false;
					if (m_PrevTime < 0) {
						bReset = true;
					} else {
						const REFERENCE_TIME Diff = (m_PrevTime + CalcFrameTime(m_SampleCount, m_Adjust1Seg)) - StartTime;
						if (std::llabs(Diff) > MAX_SAMPLE_TIME_JITTER) {
							bReset = true;
							LIBISDB_TRACE(
								LIBISDB_STR("Reset H.264 sample time (Diff = {:.5f})\n"),
								(double)Diff / (double)REFERENCE_TIME_SECOND);
						}
					}
					if (bReset) {
						m_PrevTime = StartTime;
						m_SampleCount = 0;
					}
				}
			}

			hr = S_OK;
			m_H264Parser.StoreES(pInData, InDataSize);
		} else {
			bool bHasPPS = false, bHasIDR = false, bHasRecoverySEI = false;
			size_t SPSOffset = SIZE_MAX;
			size_t EntryOffset = 0;
			ScanH264EntryPoint(pInData, InDataSize, &bHasSPS, &bHasPPS, &bHasIDR, &bHasRecoverySEI, &SPSOffset, &EntryOffset);

			if (bHasSPS)
				m_SeenSPS = true;
			if (bHasPPS)
				m_SeenPPS = true;

			size_t OutputOffset = 0;
			if (m_WaitForKeyFrame) {
				if (bHasSPS) {
					m_WaitForKeyFrame = false;
					m_DroppedSamples = 0;
					m_Discontinuity = true;
					OutputOffset = (EntryOffset < static_cast<size_t>(InDataSize)) ? EntryOffset : 0;
				} else if (m_DroppedSamples >= 90) {
					m_WaitForKeyFrame = false;
					m_DroppedSamples = 0;
					m_Discontinuity = true;
				} else {
					m_H264Parser.StoreES(pInData, InDataSize);
					m_DroppedSamples++;
					bDropSample = true;
				}
			}

			if (!bDropSample) {
				if (m_AttachMediaType && bHasSPS) {
					if (SPSOffset != SIZE_MAX && SPSOffset < static_cast<size_t>(InDataSize)) {
						H264AccessUnit ProbeAU;
						if (ProbeAU.SetData(pInData + SPSOffset, InDataSize - SPSOffset)
								&& ProbeAU.ParseHeader()
								&& ProbeAU.GetHorizontalSize() > 0
								&& ProbeAU.GetVerticalSize() > 0) {
							ProbeWidth = ProbeAU.GetHorizontalSize();
							ProbeHeight = ProbeAU.GetVerticalSize();
						}
					}
				}
				if (m_AttachMediaType && m_ForceMediaTypeOnKeyFrame
						&& (ProbeWidth > 0 || (m_VideoInfo.OriginalWidth > 0 && m_VideoInfo.OriginalHeight > 0))) {
					bForceMediaType = true;
					m_ForceMediaTypeOnKeyFrame = false;
				}
				const BYTE *pOutSrc = pInData + OutputOffset;
				const LONG OutDataSize = InDataSize - static_cast<LONG>(OutputOffset);
				hr = pOut->SetActualDataLength(OutDataSize);
				if (SUCCEEDED(hr)) {
					::CopyMemory(pOutData, pOutSrc, OutDataSize);
					pOut->SetDiscontinuity((m_Discontinuity || bInputDiscontinuity) ? TRUE : FALSE);
					m_Discontinuity = false;
				}
				if (SUCCEEDED(hr))
					m_H264Parser.StoreES(pOutSrc, OutDataSize);
				if (SUCCEEDED(hr))
					m_HasDeliveredVideo = true;
			}
		}

		if (m_pStreamCallback)
			m_pStreamCallback->OnStream(MAKEFOURCC('H','2','6','4'), pInData, InDataSize);
	}

	if (bDropSample)
		return S_FALSE;

	if (!m_OutSampleQueue.empty()) {
		do {
			SampleData *pSampleData = m_OutSampleQueue.front();

			hr = pOut->SetActualDataLength(static_cast<long>(pSampleData->GetSize()));
			if (SUCCEEDED(hr)) {
				::CopyMemory(pOutData, pSampleData->GetData(), pSampleData->GetSize());

				if (pSampleData->HasTimestamp())
					pOut->SetTime(&pSampleData->m_StartTime, &pSampleData->m_EndTime);
				else
					pOut->SetTime(nullptr, nullptr);

				if (pSampleData->m_ChangeSize)
					AttachMediaType(pOut, pSampleData->m_Width, pSampleData->m_Height);
				else
					pOut->SetMediaType(nullptr);

				hr = m_pOutput->Deliver(pOut);
			}
			m_OutSampleQueue.pop_front();
			m_SampleDataPool.Restore(pSampleData);
			if (FAILED(hr))
				break;
		} while (!m_OutSampleQueue.empty());

		pOut->SetActualDataLength(0);

		ClearSampleDataQueue(&m_OutSampleQueue);
	}

	if (SUCCEEDED(hr)) {
		if (pOut->GetActualDataLength() > 0) {
			if (bForceMediaType || (ProbeWidth > 0 && ProbeHeight > 0)) {
				int Width = ProbeWidth;
				int Height = ProbeHeight;
				if ((Width <= 0 || Height <= 0) && bForceMediaType) {
					Width = m_VideoInfo.OriginalWidth;
					Height = m_VideoInfo.OriginalHeight;
				}
				AttachMediaType(pOut, Width, Height, bForceMediaType);
			} else if (m_ChangeSize) {
				const int Width = m_VideoInfo.OriginalWidth;
				const int Height = m_VideoInfo.OriginalHeight;
				if (Width > 0 && Height > 0)
					AttachMediaType(pOut, Width, Height, false);
			}
			hr = S_OK;
		} else {
			hr = S_FALSE;
		}
	}

	return hr;
}


HRESULT H264ParserFilter::Receive(IMediaSample *pSample)
{
	const AM_SAMPLE2_PROPERTIES *pProps = m_pInput->SampleProps();
	if (pProps->dwStreamId != AM_STREAM_MEDIA)
		return m_pOutput->Deliver(pSample);

	IMediaSample *pOutSample;
	HRESULT hr;

	hr = InitializeOutputSample(pSample, &pOutSample);
	if (FAILED(hr))
		return hr;
	hr = Transform(pSample, pOutSample);
	if (SUCCEEDED(hr)) {
		if (hr == S_OK)
			hr = m_pOutput->Deliver(pOutSample);
		else if (hr == S_FALSE)
			hr = S_OK;
		m_bSampleSkipped = FALSE;
	}

	pOutSample->Release();

	return hr;
}


bool H264ParserFilter::SetAdjustSampleOptions(AdjustSampleFlag Flags)
{
	CAutoLock Lock(&m_ParserLock);

	const bool bAdjustTime = !!(Flags & AdjustSampleFlag::Time);
	const bool bAdjustFrameRate = !!(Flags & AdjustSampleFlag::FrameRate);
	const bool bAdjust1Seg = !!(Flags & AdjustSampleFlag::OneSeg);
	const bool bReset = (m_AdjustTime != bAdjustTime)
		|| (bAdjustTime && (m_AdjustFrameRate != bAdjustFrameRate || m_Adjust1Seg != bAdjust1Seg));

	m_AdjustTime = bAdjustTime;
	m_AdjustFrameRate = bAdjustFrameRate;
	m_Adjust1Seg = bAdjust1Seg;

	if (bReset)
		Reset();

	return true;
}


void H264ParserFilter::Reset()
{
	m_H264Parser.Reset();
	m_PrevTime = -1;
	m_SampleCount = 0;
	m_ChangeSize = false;
	m_Discontinuity = true;
	m_WaitForKeyFrame = true;
	m_SeenSPS = false;
	m_SeenPPS = false;
	m_DroppedSamples = 0;
	ClearSampleDataQueue(&m_SampleQueue);
	ClearSampleDataQueue(&m_OutSampleQueue);
}


void H264ParserFilter::ClearSampleDataQueue(SampleDataQueue *pQueue)
{
	while (!pQueue->empty()) {
		m_SampleDataPool.Restore(pQueue->front());
		pQueue->pop_front();
	}
}


HRESULT H264ParserFilter::AttachMediaType(IMediaSample *pSample, int Width, int Height, bool bForce)
{
	CMediaType MediaType(m_pOutput->CurrentMediaType());
	VIDEOINFOHEADER *pVideoInfo =
		(*MediaType.FormatType() == FORMAT_VideoInfo && MediaType.FormatLength() >= sizeof(VIDEOINFOHEADER))
			? reinterpret_cast<VIDEOINFOHEADER *>(MediaType.Format()) : nullptr;
	HRESULT hr = S_FALSE;

	if (pVideoInfo) {
		const bool bSizeChanged = (Width > 0 && Height > 0)
			&& (pVideoInfo->bmiHeader.biWidth != Width || pVideoInfo->bmiHeader.biHeight != Height);

		if (bSizeChanged || bForce) {
			if (Width > 0 && Height > 0) {
				pVideoInfo->bmiHeader.biWidth = Width;
				pVideoInfo->bmiHeader.biHeight = Height;
			}
			if (!bSizeChanged) {
				pVideoInfo->dwBitRate = (pVideoInfo->dwBitRate == INITIAL_BITRATE) ? (INITIAL_BITRATE + 1) : INITIAL_BITRATE;
			}
			IPin *pConnected = m_pOutput->GetConnected();
			if (pConnected == nullptr || pConnected->QueryAccept(&MediaType) == S_OK) {
				hr = pSample->SetMediaType(&MediaType);
				if (SUCCEEDED(hr))
					m_pOutput->SetMediaType(&MediaType);
			}
		}
	}

	return hr;
}


void H264ParserFilter::OnAccessUnit(const H264Parser *pParser, const H264AccessUnit *pAccessUnit)
{
	int OrigWidth, OrigHeight;
	OrigWidth = pAccessUnit->GetHorizontalSize();
	OrigHeight = pAccessUnit->GetVerticalSize();
	bool bChangeSize = false;

	if (m_AttachMediaType
			&& (m_VideoInfo.OriginalWidth != OrigWidth ||
				m_VideoInfo.OriginalHeight != OrigHeight)) {
		bChangeSize = true;
		m_ChangeSize = true;
	}

	if (m_AdjustTime) {
		// ワンセグは1フレーム単位でタイムスタンプを設定しないとかくつく
		SampleData *pSampleData = m_SampleDataPool.Get(*pAccessUnit);

		if (pSampleData != nullptr) {
			if (bChangeSize)
				pSampleData->ChangeSize(OrigWidth, OrigHeight);

			if (m_AdjustFrameRate && m_PrevTime >= 0) {
				m_SampleQueue.push_back(pSampleData);
			} else {
				if (m_PrevTime >= 0) {
					const REFERENCE_TIME StartTime = m_PrevTime + CalcFrameTime(m_SampleCount, m_Adjust1Seg);
					const REFERENCE_TIME EndTime = m_PrevTime + CalcFrameTime(m_SampleCount + 1, m_Adjust1Seg);
					pSampleData->SetTime(StartTime, EndTime);
				}
				m_OutSampleQueue.push_back(pSampleData);
			}
		}
		m_SampleCount++;
	}

	int DisplayWidth, DisplayHeight;
	int AspectX = 0, AspectY = 0;

	DisplayWidth = OrigWidth;
	DisplayHeight = OrigHeight;

	uint16_t SARX = 0, SARY = 0;
	if (pAccessUnit->GetSAR(&SARX, &SARY) && SARX != 0 && SARY != 0) {
		SARToDAR(SARX, SARY, OrigWidth, OrigHeight, &AspectX, &AspectY);
	} else {
		SARToDAR(1, 1, OrigWidth, OrigHeight, &AspectX, &AspectY);
	}

	VideoInfo Info(OrigWidth, OrigHeight, DisplayWidth, DisplayHeight, AspectX, AspectY);

	H264AccessUnit::TimingInfo TimingInfo;
	if (pAccessUnit->GetTimingInfo(&TimingInfo)) {
		// 実際のフレームレートではない
		Info.FrameRate.Num = TimingInfo.TimeScale;
		Info.FrameRate.Denom = TimingInfo.NumUnitsInTick;
	}

	if (Info != m_VideoInfo) {
		// 映像のサイズ及びフレームレートが変わった
		m_VideoInfo = Info;

		LIBISDB_TRACE(
			LIBISDB_STR("H.264 access unit {} x {} [SAR {}:{} (DAR {}:{})] {}/{}\n"),
			OrigWidth, OrigHeight, SARX, SARY, AspectX, AspectY,
			Info.FrameRate.Num, Info.FrameRate.Denom);

		// 通知
		NotifyVideoInfo();
	}
}




H264ParserFilter::SampleData::SampleData(const DataBuffer &Data)
	: DataBuffer(Data)
{
	ResetProperties();
}


void H264ParserFilter::SampleData::ResetProperties()
{
	m_StartTime = -1;
	m_EndTime = -1;
	m_ChangeSize = false;
}


void H264ParserFilter::SampleData::SetTime(REFERENCE_TIME StartTime, REFERENCE_TIME EndTime)
{
	m_StartTime = StartTime;
	m_EndTime = EndTime;
}


void H264ParserFilter::SampleData::ChangeSize(int Width, int Height)
{
	m_ChangeSize = true;
	m_Width = Width;
	m_Height = Height;
}




H264ParserFilter::SampleDataPool::SampleDataPool()
	: m_MaxData(256)
	, m_DataCount(0)
{
}


H264ParserFilter::SampleDataPool::~SampleDataPool()
{
	LIBISDB_TRACE(
		LIBISDB_STR("H264ParserFilter::SampleDataPool::~SampleDataPool() Data count {} / {}\n"),
		m_DataCount, m_MaxData);

	Clear();
}


void H264ParserFilter::SampleDataPool::Clear()
{
	CAutoLock Lock(&m_Lock);

	while (!m_Queue.empty()) {
		delete m_Queue.back();
		m_Queue.pop_back();
	}

	m_DataCount = 0;
}


H264ParserFilter::SampleData * H264ParserFilter::SampleDataPool::Get(const DataBuffer &Data)
{
	CAutoLock Lock(&m_Lock);

	if (m_Queue.empty()) {
		if (m_DataCount >= m_MaxData)
			return nullptr;
		m_DataCount++;
		return new SampleData(Data);
	}

	SampleData *pData = m_Queue.back();
	pData->ResetProperties();
	const size_t Size = Data.GetSize();
	if (pData->SetData(Data.GetData(), Size) < Size)
		return nullptr;
	m_Queue.pop_back();
	return pData;
}


void H264ParserFilter::SampleDataPool::Restore(SampleData *pData)
{
	CAutoLock Lock(&m_Lock);

	m_Queue.push_back(pData);
}


} // namespace LibISDB::DirectShow
