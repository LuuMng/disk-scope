// lang.h - tiny runtime translation table for the human readable surfaces.
//
// Machine formats (JSON, CSV, HTML) stay English so downstream scripts see a
// stable schema; help text, diagnostics and the text report follow the UI
// language, picked from --lang, SIZE_LANG or the Windows display language.
#pragma once

namespace ss {

enum class Lang { En, Zh };

// Windows display language, overridable with SIZE_LANG=en|zh.
Lang detect_system_lang();

void set_lang(Lang lang);
Lang lang();
bool is_zh();

// Picks the string matching the active language. Both arguments must be
// literals: nothing is copied, only the pointer is returned.
const char* tr(const char* en, const char* zh);

}  // namespace ss
