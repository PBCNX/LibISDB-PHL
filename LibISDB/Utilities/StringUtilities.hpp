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

/**
 @file   StringUtilities.hpp
 @brief  文字列操作
 @author DBCTRADO
*/


#ifndef LIBISDB_STRING_UTILITIES_H
#define LIBISDB_STRING_UTILITIES_H


#if !defined(_MSC_VER) && __has_include(<strings.h>)
#include <strings.h>
#endif

#include <cctype>
#include <cstdint>
#include <cwctype>


namespace LibISDB
{

	template<typename T> inline bool StringIsEmpty(const T *pString) {
		return (pString == nullptr) || (pString[0] == '\0');
	}

	template<typename T> constexpr std::size_t StringLength(const T *pString) {
		return std::char_traits<T>::length(pString);
	}
	inline std::size_t StringLength(const char *pString, std::size_t Length) { return ::strnlen(pString, Length); }
	inline std::size_t StringLength(const wchar_t *pString, std::size_t Length) { return ::wcsnlen(pString, Length); }

LIBISDB_PRAGMA_MSVC(warning(push))
LIBISDB_PRAGMA_MSVC(warning(disable:4996))
	inline void StringCopy(char *pDstString, const char *pSrcString) { std::strcpy(pDstString, pSrcString); }
	inline void StringCopy(wchar_t *pDstString, const wchar_t *pSrcString) { std::wcscpy(pDstString, pSrcString); }
LIBISDB_PRAGMA_MSVC(warning(pop))

#if defined(_MSC_VER)
	inline void StringCopy(char *pDstString, const char *pSrcString, std::size_t Length) {
		::strncpy_s(pDstString, Length, pSrcString, _TRUNCATE);
	}
	inline void StringCopy(wchar_t *pDstString, const wchar_t *pSrcString, std::size_t Length) {
		::wcsncpy_s(pDstString, Length, pSrcString, _TRUNCATE);
	}
#else
	inline void StringCopy(char *pDstString, const char *pSrcString, std::size_t Length) {
		std::snprintf(pDstString, Length, "%s", pSrcString);
	}
	inline void StringCopy(wchar_t *pDstString, const wchar_t *pSrcString, std::size_t Length) {
		std::swprintf(pDstString, Length, L"%ls", pSrcString);
	}
#endif

	template<typename T, std::size_t N> inline void StringCopy(T (&DstString)[N], const T *pSrcString) {
		StringCopy(DstString, pSrcString, N);
	}

	inline int StringCompare(const char *pString1, const char *pString2) {
		return std::strcmp(pString1, pString2);
	}
	inline int StringCompare(const wchar_t *pString1, const wchar_t *pString2) {
		return std::wcscmp(pString1, pString2);
	}
	inline int StringCompare(const char *pString1, const char *pString2, std::size_t Length) {
		return std::strncmp(pString1, pString2, Length);
	}
	inline int StringCompare(const wchar_t *pString1, const wchar_t *pString2, std::size_t Length) {
		return std::wcsncmp(pString1, pString2, Length);
	}

#if defined(_MSC_VER)
	inline int StringCompareI(const char *pString1, const char *pString2) {
		return ::_stricmp(pString1, pString2);
	}
	inline int StringCompareI(const wchar_t *pString1, const wchar_t *pString2) {
		return ::_wcsicmp(pString1, pString2);
	}
	inline int StringCompareI(const char *pString1, const char *pString2, std::size_t Length) {
		return ::_strnicmp(pString1, pString2, Length);
	}
	inline int StringCompareI(const wchar_t *pString1, const wchar_t *pString2, std::size_t Length) {
		return ::_wcsnicmp(pString1, pString2, Length);
	}
#else
	inline int StringCompareI(const char *pString1, const char *pString2) {
		return ::strcasecmp(pString1, pString2);
	}
	inline int StringCompareI(const wchar_t *pString1, const wchar_t *pString2) {
		return ::wcscasecmp(pString1, pString2);
	}
	inline int StringCompareI(const char *pString1, const char *pString2, std::size_t Length) {
		return ::strncasecmp(pString1, pString2, Length);
	}
	inline int StringCompareI(const wchar_t *pString1, const wchar_t *pString2, std::size_t Length) {
		return ::wcsncasecmp(pString1, pString2, Length);
	}
#endif

	template<typename T> inline void StringAppend(T *pDstString, std::size_t Length, const T *pAppend) {
		const std::size_t Offset = StringLength(pDstString, Length);
		if (Offset < Length)
			StringCopy(pDstString + Offset, pAppend, Length - Offset);
	}
	template<typename T, std::size_t N> inline void StringAppend(T (&DstString)[N], const T *pAppend) {
		StringAppend(DstString, N, pAppend);
	}

	inline char ToUpper(char c) { return static_cast<char>(std::toupper(c)); }
	inline wchar_t ToUpper(wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); }
	inline char ToLower(char c) { return static_cast<char>(std::tolower(c)); }
	inline wchar_t ToLower(wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); }

	template<typename TChar, typename TTraits = std::char_traits<TChar>>
	inline int StringCompareI(
		std::basic_string_view<TChar, TTraits> String1,
		std::basic_string_view<TChar, TTraits> String2)
	{
		auto it1  = String1.begin();
		auto end1 = String1.end();
		auto it2  = String2.begin();
		auto end2 = String2.end();

		for (;(it1 != end1) && (it2 != end2); ++it1, ++it2) {
			const TChar c1 = ToLower(*it1);
			const TChar c2 = ToLower(*it2);
			if (c1 < c2)
				return -1;
			if (c1 > c2)
				return 1;
		}

		if (it1 != end1)
			return 1;
		if (it2 != end2)
			return -1;
		return 0;
	}

	template<typename TChar, typename TTraits = std::char_traits<TChar>, typename TAllocator = std::allocator<TChar>>
	inline int StringCompareI(
		const std::basic_string<TChar, TTraits, TAllocator> &String1,
		const std::basic_string<TChar, TTraits, TAllocator> &String2)
	{
		return StringCompareI(
			std::basic_string_view<TChar, TTraits>(String1),
			std::basic_string_view<TChar, TTraits>(String2));
	}

	inline bool StringEqualsI(StringView String1, StringView String2) {
		return String1.length() == String2.length() && StringCompareI(String1, String2) == 0;
	}

	inline bool IsJapaneseText(const wchar_t *pText, int Length)
	{
		for (int i = 0; i < Length; i++) {
			uint32_t Char = static_cast<uint16_t>(pText[i]);
			if (Char >= 0xD800 && Char <= 0xDBFF && i + 1 < Length) {
				const uint32_t Low = static_cast<uint16_t>(pText[i + 1]);
				if (Low >= 0xDC00 && Low <= 0xDFFF) {
					Char = 0x10000 + ((Char - 0xD800) << 10) + (Low - 0xDC00);
					i++;
				}
			}
			if ((Char >= 0x3000 && Char <= 0x30FF)
					|| (Char >= 0x31F0 && Char <= 0x31FF)
					|| (Char >= 0x3400 && Char <= 0x9FFF)
					|| (Char >= 0xF900 && Char <= 0xFAFF)
					|| (Char >= 0xFF01 && Char <= 0xFF9F)
					|| (Char >= 0xFFE0 && Char <= 0xFFE6)
					|| (Char >= 0x20000 && Char <= 0x323AF))
				return true;
		}
		return false;
	}

	inline bool IsLineStartProhibitChar(wchar_t Char)
	{
		static const wchar_t Prohibit[] =
			L")）]］｣」』】〉》”、。,，.．!！?？ー〜～…・ァィゥェォッャュョヮヵヶぁぃぅぇぉっゃゅょゎゝゞ々";
		for (const wchar_t *p = Prohibit; *p != L'\0'; p++) {
			if (*p == Char)
				return true;
		}
		return false;
	}

	inline bool IsLineEndProhibitChar(wchar_t Char)
	{
		static const wchar_t Prohibit[] =
			L"(（[［｢「『【〈《“#＃▽▼";
		for (const wchar_t *p = Prohibit; *p != L'\0'; p++) {
			if (*p == Char)
				return true;
		}
		return false;
	}

	inline int BreakLineLength(const wchar_t *pText, int Length, bool fJapaneseHyphnation)
	{
		if (Length < 1) {
			if (pText == nullptr || pText[0] == L'\0')
				return 1;
			if (pText[0] >= 0xD800 && pText[0] <= 0xDBFF
					&& pText[1] >= 0xDC00 && pText[1] <= 0xDFFF)
				return 2;
			return 1;
		}

		int FullLength = 0;
		while (pText[FullLength] != L'\0' && pText[FullLength] != L'\r'
				&& pText[FullLength] != L'\n')
			FullLength++;

		if (IsJapaneseText(pText, FullLength)) {
			if (fJapaneseHyphnation && Length > 1) {
				const wchar_t *p = pText + Length - 1;
				if (IsLineEndProhibitChar(*p)) {
					p--;
					while (p >= pText) {
						if (!IsLineEndProhibitChar(*p)) {
							Length = static_cast<int>(p - pText) + 1;
							break;
						}
						p--;
					}
				} else if (IsLineStartProhibitChar(*(p + 1))) {
					while (p > pText) {
						if (!IsLineStartProhibitChar(*p)) {
							if (IsLineEndProhibitChar(*(p - 1))) {
								p--;
								while (p >= pText) {
									if (!IsLineEndProhibitChar(*p)) {
										Length = static_cast<int>(p - pText) + 1;
										break;
									}
									p--;
								}
							} else {
								Length = static_cast<int>(p - pText);
							}
							break;
						}
						p--;
					}
				}
			}
			return Length;
		}

		if (Length < FullLength) {
			for (int i = Length - 1; i >= 0; i--) {
				if (pText[i] == L' ')
					return i + 1;
			}
		}
		return Length;
	}

} // namespace LibISDB


#endif // ifndef LIBISDB_STRING_UTILITIES_H
