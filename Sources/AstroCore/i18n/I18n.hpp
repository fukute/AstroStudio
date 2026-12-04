// The language of the texts the core makes (messages, names and labels of the processes).
//
// The texts are written in Japanese in the source; tr("…") gives the text in the language that was set
// (English: the table in I18nTable_en.inc, made with tools/i18n_core.py). A text not in the table stays
// as it is. Set the language once, before the core is used (as_set_language): texts made before keep
// the language they were made in.
#pragma once

#include <string>

namespace astro {
namespace i18n {

enum class Language { Japanese, English };

void setLanguage(Language l);
bool setLanguage(const std::string& code);  // "ja", "en" (or "en-US" …); false: not known (Japanese)
Language language();
const char* code();                         // "ja" / "en"

// the text in the current language (the same pointer when there is nothing to change)
const char* tr(const char* japanese);
std::string tr(const std::string& japanese);

// a text that is also a key (the category of a process, which the apps compare): kept in Japanese where
// it is made, translated where it is shown (as_translate). Marks it for tools/i18n_core.py.
#define ASTRO_TR_KEY(s) s

}  // namespace i18n

using i18n::tr;

}  // namespace astro
