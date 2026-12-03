#include "OpdsParser.h"

#include <Logging.h>
#include <XmlParserUtils.h>

#include <cstring>
#include <utility>

namespace {
constexpr size_t MAX_TITLE_CHARS = 160;
constexpr size_t MAX_AUTHOR_CHARS = 120;
constexpr size_t MAX_ID_CHARS = 128;
constexpr size_t MAX_HREF_CHARS = 768;
constexpr size_t MAX_SEARCH_TEMPLATE_CHARS = 768;
constexpr size_t MAX_PAGE_URL_CHARS = 768;
}  // namespace

OpdsParser::OpdsParser(OpdsEntry* entries, const size_t entryCapacity)
    : entries(entries), entryCapacity(entryCapacity) {
  if (!entries || entryCapacity == 0) {
    errorOccured = true;
    errorReason = OpdsParserError::NO_ENTRY_BUFFER;
    LOG_DBG("OPDS", "No entry buffer supplied");
  }

  resetXmlParser();
}

OpdsParser::~OpdsParser() { destroyXmlParser(parser); }

size_t OpdsParser::write(uint8_t c) { return write(&c, 1); }

bool OpdsParser::feedExpat(const char* data, const size_t len) {
  if (!parser || len == 0) return true;
  const char* currentPos = data;
  size_t remaining = len;
  // Keep Expat's incremental buffer compact so it fits cleanly alongside TLS on ESP32-C3.
  constexpr size_t chunkSize = 512;

  while (remaining > 0) {
    const size_t toRead = remaining < chunkSize ? remaining : chunkSize;
    void* const buf = XML_GetBuffer(parser, toRead);
    if (!buf) {
      if (entryCount > 0) {
        // Keep already-parsed valid entries instead of throwing away the whole feed.
        stoppedCleanly = true;
      } else {
        errorOccured = true;
        errorReason = OpdsParserError::BUFFER_MEMORY;
        LOG_DBG("OPDS", "Couldn't allocate memory for buffer");
      }
      destroyXmlParser(parser);
      parser = nullptr;
      return false;
    }

    memcpy(buf, currentPos, toRead);

    if (XML_ParseBuffer(parser, static_cast<int>(toRead), 0) == XML_STATUS_ERROR) {
      LOG_DBG("OPDS", "Parse error at line %lu: %s (parsed %zu entries)", XML_GetCurrentLineNumber(parser),
              XML_ErrorString(XML_GetErrorCode(parser)), entryCount);
      if (entryCount > 0) {
        // Partial-feed recovery: preserve valid entries parsed before a malformed tail/entry.
        stoppedCleanly = true;
      } else {
        errorOccured = true;
        errorReason = OpdsParserError::XML_PARSE;
      }
      destroyXmlParser(parser);
      parser = nullptr;
      return false;
    }
    currentPos += toRead;
    remaining -= toRead;
  }
  return true;
}

size_t OpdsParser::write(const uint8_t* xmlData, const size_t length) {
  if (stoppedCleanly) {
    // Already preserved valid entries after a malformed tail; drain remaining bytes silently.
    return length;
  }
  if (errorOccured || !parser) {
    errorOccured = true;
    return 0;
  }
  if (!xmlData && length > 0) {
    errorOccured = true;
    errorReason = OpdsParserError::INVALID_INPUT;
    return 0;
  }

  auto isValidXmlEntity = [](const char* seq, size_t len) -> bool {
    // seq starts with '&' and ends with ';'
    if (len < 4) return false;
    const char* body = seq + 1;
    const size_t bodyLen = len - 2;
    if (body[0] == '#') {
      if (bodyLen < 2) return false;
      if (body[1] == 'x' || body[1] == 'X') {
        if (bodyLen < 3) return false;
        for (size_t i = 2; i < bodyLen; ++i) {
          const char c = body[i];
          if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
        }
        return true;
      }
      for (size_t i = 1; i < bodyLen; ++i) {
        if (body[i] < '0' || body[i] > '9') return false;
      }
      return true;
    }
    return (bodyLen == 3 && memcmp(body, "amp", 3) == 0) || (bodyLen == 2 && memcmp(body, "lt", 2) == 0) ||
           (bodyLen == 2 && memcmp(body, "gt", 2) == 0) || (bodyLen == 4 && memcmp(body, "quot", 4) == 0) ||
           (bodyLen == 4 && memcmp(body, "apos", 4) == 0);
  };

  char out[576];
  size_t outLen = 0;
  auto flushOut = [&]() -> bool {
    if (outLen == 0) return true;
    const bool ok = feedExpat(out, outLen);
    outLen = 0;
    return ok;
  };
  auto emitChar = [&](char ch) -> bool {
    if (outLen >= sizeof(out) - 8 && !flushOut()) return false;
    out[outLen++] = ch;
    return true;
  };
  auto emitBytes = [&](const char* s, size_t n) -> bool {
    for (size_t k = 0; k < n; ++k) {
      if (!emitChar(s[k])) return false;
    }
    return true;
  };
  auto emitEscapedAmpCarry = [&]() -> bool {
    // Replace &nbsp; with plain space; escape unknown HTML entities / bare '&' so Expat never aborts.
    if (ampCarryLen == 6 && memcmp(ampCarry, "&nbsp;", 6) == 0) {
      ampCarryLen = 0;
      return emitChar(' ');
    }
    if (!emitBytes("&amp;", 5)) return false;
    const bool ok = ampCarryLen > 1 ? emitBytes(ampCarry + 1, ampCarryLen - 1) : true;
    ampCarryLen = 0;
    return ok;
  };

  for (size_t i = 0; i < length; ++i) {
    const unsigned char uc = xmlData[i];
    // Strip UTF-8 BOM and any leading whitespace/garbage before the first '<'
    if (!seenFirstTag) {
      if (uc == '<') {
        seenFirstTag = true;
      } else {
        continue;
      }
    }

    // Replace illegal XML 1.0 control bytes with spaces
    char ch = static_cast<char>(uc);
    if (uc < 0x20 && uc != '\t' && uc != '\n' && uc != '\r') {
      ch = ' ';
    }

    if (ampCarryLen > 0) {
      if (ch == ';') {
        if (ampCarryLen < sizeof(ampCarry)) ampCarry[ampCarryLen++] = ';';
        if (isValidXmlEntity(ampCarry, ampCarryLen)) {
          if (!emitBytes(ampCarry, ampCarryLen)) return stoppedCleanly ? length : 0;
          ampCarryLen = 0;
        } else {
          if (!emitEscapedAmpCarry()) return stoppedCleanly ? length : 0;
        }
        continue;
      }
      const bool validNameChar = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                                 ch == '#' || ch == '_' || ch == '-';
      if (validNameChar && ampCarryLen < sizeof(ampCarry) - 1) {
        ampCarry[ampCarryLen++] = ch;
        continue;
      }
      // Bare '&' or non-entity sequence: emit escaped '&amp;' + accumulated tail, then reprocess ch
      if (!emitEscapedAmpCarry()) return stoppedCleanly ? length : 0;
      if (ch == '&') {
        ampCarry[0] = '&';
        ampCarryLen = 1;
        continue;
      }
    } else if (ch == '&') {
      ampCarry[0] = '&';
      ampCarryLen = 1;
      continue;
    }

    if (!emitChar(ch)) return stoppedCleanly ? length : 0;
  }

  if (!flushOut()) return stoppedCleanly ? length : 0;
  return length;
}

void OpdsParser::flush() {
  if (!parser) return;
  if (ampCarryLen > 0) {
    char tail[24];
    memcpy(tail, "&amp;", 5);
    const size_t extra = ampCarryLen > 1 ? static_cast<size_t>(ampCarryLen - 1) : 0;
    if (extra > 0) memcpy(tail + 5, ampCarry + 1, extra);
    ampCarryLen = 0;
    if (!feedExpat(tail, 5 + extra)) return;
  }
  if (XML_Parse(parser, nullptr, 0, XML_TRUE) != XML_STATUS_OK) {
    if (entryCount == 0) {
      errorOccured = true;
      errorReason = OpdsParserError::XML_PARSE;
    }
    destroyXmlParser(parser);
    parser = nullptr;
  }
}

bool OpdsParser::parse(const uint8_t* xmlData, const size_t length) {
  clear();
  if (!xmlData && length > 0) {
    errorOccured = true;
    errorReason = OpdsParserError::INVALID_INPUT;
    return false;
  }

  if (length > 0) {
    write(xmlData, length);
  }
  flush();
  return !error();
}

bool OpdsParser::error() const { return errorOccured; }

void OpdsParser::clear() {
  entryCount = 0;
  truncated = false;
  searchTemplate.clear();
  nextPageUrl.clear();
  prevPageUrl.clear();
  currentEntry = OpdsEntry{};
  currentText.clear();
  inEntry = inTitle = inAuthor = inAuthorName = inId = false;
  errorOccured = !entries || entryCapacity == 0;
  errorReason = errorOccured ? OpdsParserError::NO_ENTRY_BUFFER : OpdsParserError::NONE;
  seenFirstTag = false;
  stoppedCleanly = false;
  ampCarryLen = 0;
  resetXmlParser();
}

bool OpdsParser::resetXmlParser() {
  if (parser) {
    if (XML_ParserReset(parser, nullptr) != XML_TRUE) {
      destroyXmlParser(parser);
    }
  }

  if (!parser) {
    parser = XML_ParserCreate(nullptr);
    if (!parser) {
      errorOccured = true;
      errorReason = OpdsParserError::PARSER_MEMORY;
      LOG_DBG("OPDS", "Couldn't allocate memory for parser");
      return false;
    }
  }

  XML_SetUserData(parser, this);
  XML_SetElementHandler(parser, startElement, endElement);
  XML_SetCharacterDataHandler(parser, characterData);
  return true;
}

const char* OpdsParser::findAttribute(const XML_Char** atts, const char* name) {
  for (int i = 0; atts[i]; i += 2) {
    if (strcmp(atts[i], name) == 0) return atts[i + 1];
  }
  return nullptr;
}

void OpdsParser::assignBounded(std::string& target, const char* value, const size_t maxLen) {
  if (!value) {
    target.clear();
    return;
  }
  target.assign(value, strnlen(value, maxLen));
}

void OpdsParser::appendBounded(std::string& target, const char* value, const size_t len, const size_t maxLen) {
  if (target.size() >= maxLen) return;
  const size_t remaining = maxLen - target.size();
  target.append(value, len < remaining ? len : remaining);
}

void XMLCALL OpdsParser::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<OpdsParser*>(userData);

  if (strcmp(name, "link") == 0 || strstr(name, ":link") != nullptr) {
    const char* href = findAttribute(atts, "href");
    if (href) {
      const char* rel = findAttribute(atts, "rel");
      const char* type = findAttribute(atts, "type");

      if (rel && strcmp(rel, "search") == 0) {
        if (strstr(href, "{searchTerms}") != nullptr) {
          assignBounded(self->searchTemplate, href, MAX_SEARCH_TEMPLATE_CHARS);
        }
      } else if (rel && strcmp(rel, "next") == 0 && !self->inEntry) {
        assignBounded(self->nextPageUrl, href, MAX_PAGE_URL_CHARS);
      } else if (rel && (strcmp(rel, "previous") == 0 || strcmp(rel, "prev") == 0) && !self->inEntry) {
        assignBounded(self->prevPageUrl, href, MAX_PAGE_URL_CHARS);
      }

      if (self->inEntry) {
        const bool isEpubType =
            (type && strstr(type, "application/epub+zip") != nullptr) ||
            (href && (strstr(href, ".epub") != nullptr || strstr(href, ".EPUB") != nullptr));
        const bool isRestrictedRel = rel && (strstr(rel, "/buy") != nullptr || strstr(rel, "/borrow") != nullptr ||
                                             strstr(rel, "/subscribe") != nullptr || strstr(rel, "/sample") != nullptr);
        const bool isDownloadRel = !rel || strstr(rel, "opds-spec.org/acquisition") != nullptr ||
                                   strcmp(rel, "enclosure") == 0 || strcmp(rel, "alternate") == 0;
        if (isEpubType && isDownloadRel && !isRestrictedRel) {
          // Prefer open-access / plain EPUB links over derived formats when multiple
          // acquisition links are present for one entry.
          const bool isOpenAccess = rel && strstr(rel, "open-access") != nullptr;
          const bool isPlainEpub = strstr(href, ".epub") != nullptr || strstr(href, "/epub/") != nullptr;
          const bool alreadyHasPlainEpub = self->currentEntry.type == OpdsEntryType::BOOK &&
                                           (self->currentEntry.href.find(".epub") != std::string::npos ||
                                            self->currentEntry.href.find("/epub/") != std::string::npos);
          if (self->currentEntry.type != OpdsEntryType::BOOK || isOpenAccess || (isPlainEpub && !alreadyHasPlainEpub)) {
            self->currentEntry.type = OpdsEntryType::BOOK;
            assignBounded(self->currentEntry.href, href, MAX_HREF_CHARS);
          }
        } else if (type && strstr(type, "application/atom+xml") != nullptr) {
          const bool isNonNavRel =
              rel && (strcmp(rel, "self") == 0 || strcmp(rel, "start") == 0 || strcmp(rel, "search") == 0 ||
                      strcmp(rel, "next") == 0 || strcmp(rel, "previous") == 0 || strcmp(rel, "prev") == 0 ||
                      strcmp(rel, "up") == 0 || strcmp(rel, "first") == 0 || strcmp(rel, "last") == 0);
          const bool isSubsection = rel && (strcmp(rel, "subsection") == 0 || strstr(rel, "subsection") != nullptr);
          if (!isNonNavRel && self->currentEntry.type != OpdsEntryType::BOOK &&
              (self->currentEntry.href.empty() || isSubsection)) {
            self->currentEntry.type = OpdsEntryType::NAVIGATION;
            assignBounded(self->currentEntry.href, href, MAX_HREF_CHARS);
          }
        }
      }
    }
  }

  if (strcmp(name, "entry") == 0 || strstr(name, ":entry") != nullptr) {
    self->inEntry = true;
    self->currentEntry = OpdsEntry{};
    return;
  }

  if (!self->inEntry) return;

  if (strcmp(name, "title") == 0 || strstr(name, ":title") != nullptr) {
    self->inTitle = true;
    self->currentText.clear();
  } else if (strcmp(name, "author") == 0 || strstr(name, ":author") != nullptr) {
    self->inAuthor = true;
  } else if (self->inAuthor && (strcmp(name, "name") == 0 || strstr(name, ":name") != nullptr)) {
    self->inAuthorName = true;
    self->currentText.clear();
  } else if (strcmp(name, "id") == 0 || strstr(name, ":id") != nullptr) {
    self->inId = true;
    self->currentText.clear();
  }
}

void XMLCALL OpdsParser::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<OpdsParser*>(userData);

  if (strcmp(name, "entry") == 0 || strstr(name, ":entry") != nullptr) {
    if (!self->currentEntry.title.empty() && !self->currentEntry.href.empty()) {
      if (self->entryCount < self->entryCapacity) {
        self->entries[self->entryCount++] = std::move(self->currentEntry);
      } else {
        self->truncated = true;
      }
    }
    self->inEntry = false;
  } else if (self->inEntry) {
    if (strcmp(name, "title") == 0 || strstr(name, ":title") != nullptr) {
      if (self->inTitle) self->currentEntry.title = std::move(self->currentText);
      self->inTitle = false;
    } else if (strcmp(name, "author") == 0 || strstr(name, ":author") != nullptr) {
      self->inAuthor = false;
    } else if (self->inAuthorName && (strcmp(name, "name") == 0 || strstr(name, ":name") != nullptr)) {
      self->currentEntry.author = std::move(self->currentText);
      self->inAuthorName = false;
    } else if (strcmp(name, "id") == 0 || strstr(name, ":id") != nullptr) {
      if (self->inId) self->currentEntry.id = std::move(self->currentText);
      self->inId = false;
    }
  }
}

void XMLCALL OpdsParser::characterData(void* userData, const XML_Char* s, const int len) {
  auto* self = static_cast<OpdsParser*>(userData);
  if (self->inTitle) {
    appendBounded(self->currentText, s, len, MAX_TITLE_CHARS);
  } else if (self->inAuthorName) {
    appendBounded(self->currentText, s, len, MAX_AUTHOR_CHARS);
  } else if (self->inId) {
    appendBounded(self->currentText, s, len, MAX_ID_CHARS);
  }
}
