#pragma once
#include "../CommonInfrastructure/Common.h"

// Interface texts. Each language is a UTF-8 file of `key = text` lines: Shared/Localization/lang/<code>.txt
// (common) and <Product>/Resources/lang/<code>.txt (that product). They are embedded in the executable; a file
// `lang\<code>.txt` next to it adds a language, or replaces single texts, without rebuilding.
const std::wstring& T(const char* key);                                    // missing key: English, then the key itself
std::wstring TF(const char* key, std::initializer_list<std::wstring> args); // {0}, {1}...
std::wstring TN(const char* key, int64_t n);                                // key.one / key.many, {0} = n

namespace I18n {
    struct Language { std::wstring code, name; };
    void Load(const std::wstring& code);          // "auto" follows Windows
    const std::wstring& Current();                // code in use
    std::vector<Language> Available();
}
