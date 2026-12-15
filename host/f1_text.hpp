#pragma once

#include <cstddef>
#include <string_view>

// The F1 menu's texts in the six languages of the launcher. The source text is the pt-BR sentence; tr() finds it in the table
// (host/f1_text.cpp) and gives the sentence of the chosen language, or the pt-BR one when there is none.
namespace f1text {

constexpr const char *kLanguageCodes[] = {"pt-BR", "en", "es", "fr", "de", "it"};
constexpr const char *kLanguageNames[] = {"Português (Brasil)", "English", "Español", "Français", "Deutsch", "Italiano"};
constexpr int kLanguageCount = 6;

void set_language(std::string_view code);  // unknown code: pt-BR
const char *tr(const char *pt);
std::string_view language();

// For the tests: every row has one cell per language, in the order of kLanguageCodes.
std::size_t row_count();
const char *cell(std::size_t row, int language);

}  // namespace f1text
