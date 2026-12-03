#include "LanguageRegistry.h"

#include <algorithm>
#include <array>

#include "HyphenationCommon.h"
#ifndef CROSSINK_SCRIPT_MYANMAR
#include "generated/hyph-de.trie.h"
#endif
#include "generated/hyph-en.trie.h"
#include "generated/hyph-es.trie.h"
#include "generated/hyph-fr.trie.h"
#include "generated/hyph-it.trie.h"
#include "generated/hyph-kn.trie.h"
#include "generated/hyph-ml.trie.h"
#ifndef CROSSINK_SCRIPT_MYANMAR
#include "generated/hyph-pl.trie.h"
#endif
#include "generated/hyph-pt.trie.h"
#ifndef CROSSINK_SCRIPT_MYANMAR
#include "generated/hyph-ru.trie.h"
#include "generated/hyph-sv.trie.h"
#endif
#include "generated/hyph-ta.trie.h"
#include "generated/hyph-te.trie.h"
#ifndef CROSSINK_SCRIPT_MYANMAR
#include "generated/hyph-uk.trie.h"
#endif

namespace {

// English hyphenation patterns (3/3 minimum prefix/suffix length)
LanguageHyphenator englishHyphenator(en_patterns, isLatinLetter, toLowerLatin, 3, 3);
LanguageHyphenator frenchHyphenator(fr_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator spanishHyphenator(es_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator italianHyphenator(it_patterns, isLatinLetter, toLowerLatin);
#ifndef CROSSINK_SCRIPT_MYANMAR
LanguageHyphenator germanHyphenator(de_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator russianHyphenator(ru_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator swedishHyphenator(sv_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator ukrainianHyphenator(uk_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator polishHyphenator(pl_patterns, isLatinLetter, toLowerLatin);
#endif
LanguageHyphenator portugueseHyphenator(pt_patterns, isLatinLetter, toLowerLatin);
// Indic patterns (hyph-utf8, Santhosh Thottingal, MIT) break only between
// syllables; Hyphenator also drops any break inside one. At least 3 codepoints
// each side, so no piece is a lone syllable such as "తె-".
LanguageHyphenator tamilHyphenator(ta_patterns, isTamilLetter, toLowerIdentity, 3, 3);
LanguageHyphenator teluguHyphenator(te_patterns, isTeluguLetter, toLowerIdentity, 3, 3);
LanguageHyphenator kannadaHyphenator(kn_patterns, isKannadaLetter, toLowerIdentity, 3, 3);
LanguageHyphenator malayalamHyphenator(ml_patterns, isMalayalamLetter, toLowerIdentity, 3, 3);

#ifndef CROSSINK_SCRIPT_MYANMAR
using EntryArray = std::array<LanguageEntry, 14>;
#else
using EntryArray = std::array<LanguageEntry, 9>;
#endif

const EntryArray& entries() {
  static const EntryArray kEntries = {{{"english", "en", &englishHyphenator},
                                       {"french", "fr", &frenchHyphenator},
                                       {"spanish", "es", &spanishHyphenator},
                                       {"italian", "it", &italianHyphenator},
                                       {"portuguese", "pt", &portugueseHyphenator},
#ifndef CROSSINK_SCRIPT_MYANMAR
                                       {"german", "de", &germanHyphenator},
                                       {"russian", "ru", &russianHyphenator},
                                       {"polish", "pl", &polishHyphenator},
                                       {"swedish", "sv", &swedishHyphenator},
                                       {"ukrainian", "uk", &ukrainianHyphenator},
#endif
                                       {"tamil", "ta", &tamilHyphenator},
                                       {"telugu", "te", &teluguHyphenator},
                                       {"kannada", "kn", &kannadaHyphenator},
                                       {"malayalam", "ml", &malayalamHyphenator}}};
  return kEntries;
}

}  // namespace

const LanguageHyphenator* getLanguageHyphenatorForPrimaryTag(const std::string& primaryTag) {
  const auto& allEntries = entries();
  const auto it = std::find_if(allEntries.begin(), allEntries.end(),
                               [&primaryTag](const LanguageEntry& entry) { return primaryTag == entry.primaryTag; });
  return (it != allEntries.end()) ? it->hyphenator : nullptr;
}

LanguageEntryView getLanguageEntries() {
  const auto& allEntries = entries();
  return LanguageEntryView{allEntries.data(), allEntries.size()};
}
