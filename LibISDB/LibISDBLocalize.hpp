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

// Provenance marker: libisdb-phl-pbcnx

#ifndef LIBISDB_LOCALIZE_H
#define LIBISDB_LOCALIZE_H


#include <windows.h>


namespace LibISDB
{


namespace Detail
{

	inline int &UILanguageAnswer()
	{
		static int Answer = -1;
		return Answer;
	}

}


	// [Settings] Language beside the exe: read once and cached; the fallback while SetUILanguage() has not been called.
inline bool IsUiEnglishFromIni()
{
	static const bool fEnglish = []() {
		WCHAR szIni[MAX_PATH];
		if (::GetModuleFileNameW(nullptr, szIni, ARRAYSIZE(szIni)) == 0)
			return false;

		int i = ::lstrlenW(szIni);
		while (i > 0 && szIni[i - 1] != L'.' && szIni[i - 1] != L'\\')
			i--;
		if (i <= 0 || szIni[i - 1] != L'.')
			return false;
		if (i + 3 >= ARRAYSIZE(szIni))
			return false;
		::lstrcpynW(szIni + i, L"ini", static_cast<int>(ARRAYSIZE(szIni) - i));

		return ::GetPrivateProfileIntW(L"Settings", L"Language", 0, szIni) == 1;
	}();

	return fEnglish;
}


	// Authoritative: replaces the ini fallback. Called once at startup; the language never changes, so no lock.
inline void SetUILanguage(bool fEnglish)
{
	Detail::UILanguageAnswer() = fEnglish ? 1 : 0;
}


inline bool IsUILanguageSet()
{
	return Detail::UILanguageAnswer() >= 0;
}


inline bool GetUILanguage()
{
	const int Answer = Detail::UILanguageAnswer();

	return Answer >= 0 ? Answer != 0 : IsUiEnglishFromIni();
}


inline bool IsUiEnglish()
{
	return GetUILanguage();
}

inline LPCTSTR UiText(LPCTSTR pszEnglish, LPCTSTR pszJapanese)
{
	return IsUiEnglish() ? pszEnglish : pszJapanese;
}


}


#endif
