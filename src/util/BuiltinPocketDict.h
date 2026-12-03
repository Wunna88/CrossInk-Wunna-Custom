#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace BuiltinPocketDict {

constexpr const char* kFolderSentinel = "::builtin_pocket::";

struct Entry {
  const char* en;
  const char* my;
  const char* ja;
};

bool isBuiltinFolder(const std::string& folderPath);

// Exact case-insensitive binary search in flash table. Returns entry index or -1.
int32_t findExact(const std::string& word);

// Format the definition at index as multi-line plain UTF-8 text (Myanmar + Japanese).
std::string formatDefinition(uint32_t index);

// Return the headword string for entry index.
const char* headwordAt(uint32_t index);

// Return up to maxResults close English headwords from the built-in pocket table.
std::vector<std::string> findSimilar(const std::string& word, int maxResults);

uint32_t entryCount();

}  // namespace BuiltinPocketDict
