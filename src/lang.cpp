// lang.cpp
#include "lang.h"

#include "common.h"

namespace ss {
namespace {

Lang g_lang = Lang::En;

bool starts_with_ci(const wchar_t* s, const wchar_t* prefix) {
    for (; *prefix; ++s, ++prefix) {
        if (!*s) return false;
        const wchar_t a = static_cast<wchar_t>(towlower(*s));
        const wchar_t b = static_cast<wchar_t>(towlower(*prefix));
        if (a != b) return false;
    }
    return true;
}

}  // namespace

Lang detect_system_lang() {
    if (const wchar_t* env = _wgetenv(L"SIZE_LANG")) {
        if (starts_with_ci(env, L"zh")) return Lang::Zh;
        if (starts_with_ci(env, L"en")) return Lang::En;
    }
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE) return Lang::Zh;
    return Lang::En;
}

void set_lang(Lang lang) { g_lang = lang; }

Lang lang() { return g_lang; }

bool is_zh() { return g_lang == Lang::Zh; }

const char* tr(const char* en, const char* zh) { return is_zh() ? zh : en; }

}  // namespace ss
