#include "HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <MemoryBudget.h>
#include <Serialization.h>
#include <Utf8.h>
#include <WiFi.h>
#include <Xtc.h>

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "../network/WifiSelectionActivity.h"
#include "../reader/BookReadingStats.h"
#include "../reader/BookStatsActivity.h"
#include "../reader/EpubReaderUtils.h"
#include "../util/KeyboardEntryActivity.h"
#include "BookmarkStore.h"
#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "GlobalActions.h"
#include "KOReaderCredentialStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "RecentBookProgress.h"
#include "RecentBooksStore.h"
#include "SavedItemsHomeActivity.h"
#include "SdCardFontSystem.h"
#include "components/UITheme.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/ipod/IpodTheme.h"
#include "components/themes/lyra/LyraCarouselTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"

namespace {
constexpr uint32_t CAROUSEL_CACHE_MAGIC = 0x43434152;  // "CCAR"
// Cached frames include all Home visuals, including the menu icons. Bump this
// whenever their rendering changes so stale snapshots are rebuilt after OTA.
constexpr uint16_t CAROUSEL_CACHE_VERSION = 10;
constexpr char THEME_TIP_PATH[] = "/.crosspoint/theme_tip.txt";
constexpr char THEME_TIP_MASK_PATH[] = "/.crosspoint/theme_tip_mask.txt";

void saveExplainedThemeId(uint8_t themeId) {
  Storage.mkdir("/.crosspoint");
  FsFile f;
  if (Storage.openFileForWrite("HOME", THEME_TIP_PATH, f)) {
    char buf[8];
    const int n = snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(themeId));
    if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
    f.close();
  }
}

uint32_t loadDismissedThemeGuideMask() {
  FsFile f;
  if (!Storage.openFileForRead("HOME", THEME_TIP_MASK_PATH, f)) {
    return 0;
  }
  char buf[24] = {};
  const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) return 0;
  return static_cast<uint32_t>(std::strtoul(buf, nullptr, 10));
}

void disableThemeChangedGuideForTheme(uint8_t themeId) {
  const uint32_t mask = loadDismissedThemeGuideMask() | (1u << (themeId & 31u));
  Storage.mkdir("/.crosspoint");
  FsFile f;
  if (Storage.openFileForWrite("HOME", THEME_TIP_MASK_PATH, f)) {
    char buf[24];
    const int n = snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(mask));
    if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
    f.close();
  }
}

bool consumeThemeChangedGuide(uint8_t currentThemeId) {
  // Per-theme suppression: "Don't show again" only silences THIS theme, never other themes!
  const uint32_t dismissedMask = loadDismissedThemeGuideMask();
  if ((dismissedMask & (1u << (currentThemeId & 31u))) != 0) {
    saveExplainedThemeId(currentThemeId);
    return false;
  }
  FsFile f;
  if (!Storage.openFileForRead("HOME", THEME_TIP_PATH, f)) {
    saveExplainedThemeId(currentThemeId);
    return false;
  }
  char buf[8] = {};
  const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) {
    saveExplainedThemeId(currentThemeId);
    return false;
  }
  const int stored = std::atoi(buf);
  if (stored != static_cast<int>(currentThemeId)) {
    saveExplainedThemeId(currentThemeId);
    return true;
  }
  return false;
}

void getThemeGuideInfo(uint8_t t, const char*& nameOut, const char*& descOut, const char*& sideOut,
                       const char*& frontOut) {
  switch (static_cast<CrossPointSettings::UI_THEME>(t)) {
    case CrossPointSettings::UI_THEME::CLASSIC:
      nameOut = "Classic";
      descOut = "Clean book cover card above a full-width vertical menu list.";
      sideOut = "Move up or down between your book and menu rows.";
      frontOut = "Up / Down moves focus; Read or Select lights up automatically.";
      break;
    case CrossPointSettings::UI_THEME::LYRA:
    case CrossPointSettings::UI_THEME::LYRA_3_COVERS:
      nameOut = "Lyra";
      descOut = "Refined single-cover home with soft gray highlights & clean rows.";
      sideOut = "Move up or down between your book and menu rows.";
      frontOut = "Up / Down moves focus; Read or Select switches on as needed.";
      break;
    case CrossPointSettings::UI_THEME::ROUNDEDRAFF:
      nameOut = "RoundedRaff";
      descOut = "Tall cover & info card with a Chrome T-Rex dino runner inside.";
      sideOut = "Move up or down between your book and rounded pills.";
      frontOut = "Up / Down moves focus; Read or Select switches on as needed.";
      break;
    case CrossPointSettings::UI_THEME::LYRA_CAROUSEL:
      nameOut = "Lyra Carousel";
      descOut = "5-book carousel with adaptive Read / Select controls.";
      sideOut = "Slide across 5 recent books (< >); Read lights up to open.";
      frontOut = "Left / Right moves bottom icons; Select lights up to enter.";
      break;
    case CrossPointSettings::UI_THEME::MINIMAL:
      nameOut = "Minimal";
      descOut = "Distraction-free book cover view with a Moon Phase progress badge.";
      sideOut = "Scrolls the popup list after you open Menu.";
      frontOut = "4 shortcuts: Menu, Browse, Settings, Read (hold Menu to swap book).";
      break;
    case CrossPointSettings::UI_THEME::DASHBOARD:
      nameOut = "Dashboard";
      descOut = "Book cover & live reading stats with a rising pixel rocket.";
      sideOut = "Scrolls the popup list after you open Menu.";
      frontOut = "4 shortcuts: Menu, Browse, Settings, Read (hold Menu to swap book).";
      break;
    case CrossPointSettings::UI_THEME::ZEN:
      nameOut = "Spidey";
      descOut = "Hero card, 4x Spidey progress tracker & spider-web cursor.";
      sideOut = "Jump vertically between the hero book & tile rows.";
      frontOut = "Left / Right moves cursor; Read or Select switches on per focus.";
      break;
    case CrossPointSettings::UI_THEME::BOOK:
      nameOut = "Bookshelf";
      descOut = "6-book wooden shelf with a hopping pixel cat & 2-column menu.";
      sideOut = "Hop across all 6 books (< >); Read lights up to open it.";
      frontOut = "Left / Right moves menu; Select lights up to enter.";
      break;
    case CrossPointSettings::UI_THEME::PIKACHU:
      nameOut = "TCG Card";
      descOut = "5:7 Pokemon TCG card deck with running Pikachu & random Dex #.";
      sideOut = "Flip your 5 book cards (< >); Read lights up to open.";
      frontOut = "Left / Right moves lightning highlight; Select enters menu.";
      break;
    case CrossPointSettings::UI_THEME::PHOTO_ALBUM:
      nameOut = "Photo Album";
      descOut = "3-tier accordion photo spread matching sleep cover + bottom icons.";
      sideOut = "Step through 6 book snapshots (< >); Read lights up to open.";
      frontOut = "Left / Right moves bottom icons; Select lights up to enter.";
      break;
    case CrossPointSettings::UI_THEME::IPOD:
      nameOut = "iPod";
      descOut = "Full Classic iPod OS: left menu drives live right LCD & sub-menus.";
      sideOut = "Switch books on the right LCD (< >); Read lights up to open.";
      frontOut = "Up / Down scrolls left menu & live right preview; Select enters.";
      break;
    case CrossPointSettings::UI_THEME::MARIO:
    default:
      nameOut = "Super Mario";
      descOut = "Mario World sky & clouds with stage book info card & live flagpole.";
      sideOut = "Switch World 1-1..1-5 books (< >); Read lights up to open.";
      frontOut = "Left / Right moves mushroom highlight; Select enters menu.";
      break;
  }
}
constexpr char CAROUSEL_CACHE_PATH[] = "/.crosspoint/home_carousel_cache.bin";
constexpr char CAROUSEL_CACHE_TMP_PATH[] = "/.crosspoint/home_carousel_cache.tmp";
constexpr uint32_t CAROUSEL_FRAME_MIN_FREE_AFTER_ALLOC = 64U * 1024U;
constexpr uint32_t CAROUSEL_FRAME_MIN_MAX_ALLOC_AFTER_ALLOC = 24U * 1024U;
constexpr unsigned long HOME_BOOK_SWAP_LONG_PRESS_MS = 1000;
constexpr int HOME_BOOK_SWAP_RECENT_COUNT = 2;

enum class HomeMenuAction {
  BrowseFiles,
  ContinueReading,
  RecentBooks,
  OpdsBrowser,
  ReadingStats,
  Bookmarks,
  FileTransfer,
  Settings,
};

struct HomeMenuEntry {
  const char* label;
  UIIcon icon;
  HomeMenuAction action;
};

struct HomeMenuEntries {
  static constexpr int kCapacity = 8;
  std::array<HomeMenuEntry, kCapacity> entries{};
  int count = 0;

  void push(const HomeMenuEntry& entry) {
    if (count >= kCapacity) return;
    entries[count++] = entry;
  }

  int size() const { return count; }

  const HomeMenuEntry& operator[](int index) const { return entries[index]; }
};

bool containsPoint(const Rect& rect, const int x, const int y) {
  return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
}

struct CarouselCacheHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t frameCount;
  uint32_t frameBufferSize;
  uint64_t keyHash;
  uint16_t screenWidth;
  uint16_t screenHeight;
  uint16_t centerCoverW;
  uint16_t centerCoverH;
  uint16_t sideCoverW;
  uint16_t sideCoverH;
};

uint64_t fnvHash64(const std::string& s) {
  uint64_t hash = 14695981039346656037ull;
  for (char c : s) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 1099511628211ull;
  }
  return hash;
}

bool hasAnyBookStats(const BookReadingStats& stats) {
  return stats.sessionCount > 0 || stats.totalReadingSeconds > 0 || stats.totalPagesTurned > 0 || stats.isCompleted ||
         stats.startDate.isValid() || stats.finishedDate.isValid();
}

bool hasAnyGlobalStats(const GlobalReadingStats& stats) {
  return stats.totalSessions > 0 || stats.totalReadingSeconds > 0 || stats.totalPagesTurned > 0 ||
         stats.completedBooks > 0 || stats.displayLongestReadingStreak() > 0;
}

bool hasHeapForCarouselFrameCache() {
  return ESP.getFreeHeap() >= CAROUSEL_FRAME_MIN_FREE_AFTER_ALLOC &&
         ESP.getMaxAllocHeap() >= CAROUSEL_FRAME_MIN_MAX_ALLOC_AFTER_ALLOC;
}

void appendHashedFileStateToKey(std::string& key, const std::string& path) {
  FsFile file;
  if (!Storage.openFileForRead("HOME", path, file)) {
    key += "missing";
    key += '\0';
    return;
  }

  uint64_t hash = 14695981039346656037ull;
  size_t totalBytes = 0;
  uint8_t buffer[64];
  while (true) {
    const int bytesRead = file.read(buffer, sizeof(buffer));
    if (bytesRead <= 0) break;
    totalBytes += static_cast<size_t>(bytesRead);
    for (int i = 0; i < bytesRead; ++i) {
      hash ^= buffer[i];
      hash *= 1099511628211ull;
    }
  }
  file.close();

  char digest[48];
  snprintf(digest, sizeof(digest), "%zu:%" PRIu64, totalBytes, static_cast<uint64_t>(hash));
  key += digest;
  key += '\0';
}

std::string getRecentBookCachePath(const RecentBook& book) {
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub::cachePathForFilePath(book.path, "/.crosspoint");
  }
  if (FsHelpers::hasXtcExtension(book.path)) {
    return "/.crosspoint/xtc_" + std::to_string(std::hash<std::string>{}(book.path));
  }
  if (FsHelpers::hasTxtExtension(book.path) || FsHelpers::hasMarkdownExtension(book.path)) {
    return "/.crosspoint/txt_" + std::to_string(std::hash<std::string>{}(book.path));
  }
  return "";
}

BookReadingStats loadRecentBookStats(const RecentBook& book) {
  if (!FsHelpers::hasEpubExtension(book.path) && !FsHelpers::hasXtcExtension(book.path)) {
    return BookReadingStats{};
  }

  const std::string cachePath = getRecentBookCachePath(book);
  return BookReadingStats::load(cachePath);
}

bool loadEpubHighlightedContext(const RecentBook& book, const bool loadProgress, const bool loadChapterTitle,
                                float* progressPercent, std::string* chapterTitle) {
  if (!FsHelpers::hasEpubExtension(book.path) || (!loadProgress && !loadChapterTitle)) {
    return false;
  }

  Epub epub(book.path, "/.crosspoint");
  if (!epub.load(false, true)) {
    return false;
  }

  EpubReaderUtils::Progress progress;
  if (!EpubReaderUtils::loadProgress(epub, progress, "HOME")) {
    return false;
  }

  if (loadProgress && progressPercent) {
    if (progress.hasPageCount && progress.pageCount > 0) {
      const float chapterProgress =
          static_cast<float>(progress.pageNumber + 1) / static_cast<float>(progress.pageCount);
      *progressPercent =
          std::clamp(epub.calculateProgress(progress.spineIndex, chapterProgress) * 100.0f, 0.0f, 100.0f);
    } else {
      *progressPercent = -1.0f;
    }
  }

  if (loadChapterTitle && chapterTitle) {
    chapterTitle->clear();
    const auto spineItem = epub.getSpineItem(progress.spineIndex);
    if (spineItem.tocIndex >= 0) {
      *chapterTitle = epub.getTocItem(spineItem.tocIndex).title;
    }
  }

  return true;
}

void updateRecentBookCover(const RecentBook& book) {
  if (!RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath, book.coverState)) {
    LOG_ERR("HOME", "failed to update recent book metadata: %s", book.path.c_str());
  }
}

void markCoverMissing(RecentBook& book) {
  book.coverBmpPath.clear();
  book.coverState = RecentBook::CoverState::Missing;
  updateRecentBookCover(book);
}

bool hasThumbnailPlaceholder(const std::string& coverBmpPath) {
  return coverBmpPath.find("[WIDTH]") != std::string::npos || coverBmpPath.find("[HEIGHT]") != std::string::npos;
}

std::string getReusableCoverPath(const RecentBook& book) {
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crosspoint").getThumbBmpPath();
  }
  if (FsHelpers::hasXtcExtension(book.path)) {
    return Xtc(book.path, "/.crosspoint").getThumbBmpPath();
  }
  return book.coverBmpPath;
}

bool ensureReusableCoverPath(RecentBook& book) {
  if (book.coverState == RecentBook::CoverState::Missing || hasThumbnailPlaceholder(book.coverBmpPath)) {
    return false;
  }

  const std::string reusablePath = getReusableCoverPath(book);
  if (reusablePath.empty() || reusablePath == book.coverBmpPath) {
    return false;
  }

  book.coverBmpPath = reusablePath;
  updateRecentBookCover(book);
  return true;
}

const char* savedItemsLabel(bool hasBookmarks, bool hasClippings) {
  if (hasBookmarks && hasClippings) return tr(STR_BOOKMARKS_AND_CLIPPINGS);
  if (hasClippings) return tr(STR_CLIPPINGS);
  return tr(STR_BOOKMARKS);
}

void appendHomeMenuItems(HomeMenuEntries& items, bool hasOpdsServers, bool hasReadingStats, bool hasBookmarks,
                         bool hasClippings) {
  items.push({tr(STR_BROWSE_FILES), Folder, HomeMenuAction::BrowseFiles});
  items.push({tr(STR_MENU_RECENT_BOOKS), Recent, HomeMenuAction::RecentBooks});

  if (hasOpdsServers) {
    items.push({tr(STR_OPDS_BROWSER), Library, HomeMenuAction::OpdsBrowser});
  }
  if (hasReadingStats) {
    items.push({tr(STR_READING_STATS), Chart, HomeMenuAction::ReadingStats});
  }
  if (hasBookmarks || hasClippings) {
    items.push({savedItemsLabel(hasBookmarks, hasClippings), BookmarkIcon, HomeMenuAction::Bookmarks});
  }

  items.push({tr(STR_FILE_TRANSFER), Transfer, HomeMenuAction::FileTransfer});
  items.push({tr(STR_SETTINGS_TITLE), Settings, HomeMenuAction::Settings});
}

HomeMenuEntries buildHomeMenuItems(bool hasOpdsServers, bool hasReadingStats, bool hasBookmarks, bool hasClippings) {
  HomeMenuEntries items;
  appendHomeMenuItems(items, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
  return items;
}

HomeMenuEntries buildMinimalMenuItems(bool hasOpdsServers, bool hasReadingStats, bool hasBookmarks, bool hasClippings) {
  HomeMenuEntries items;
  items.push({tr(STR_MENU_RECENT_BOOKS), Recent, HomeMenuAction::RecentBooks});

  if (hasOpdsServers) {
    items.push({tr(STR_OPDS_BROWSER), Library, HomeMenuAction::OpdsBrowser});
  }
  if (hasBookmarks || hasClippings) {
    items.push({savedItemsLabel(hasBookmarks, hasClippings), BookmarkIcon, HomeMenuAction::Bookmarks});
  }
  if (hasReadingStats) {
    items.push({tr(STR_READING_STATS), Chart, HomeMenuAction::ReadingStats});
  }

  items.push({tr(STR_FILE_TRANSFER), Transfer, HomeMenuAction::FileTransfer});
  return items;
}

HomeMenuEntries buildSelectableHomeMenuItems(bool hasOpdsServers, bool hasReadingStats, bool hasBookmarks,
                                             bool hasClippings, bool includeContinueReading) {
  HomeMenuEntries items;
  if (includeContinueReading) {
    items.push({tr(STR_CONTINUE_READING), Book, HomeMenuAction::ContinueReading});
  }
  appendHomeMenuItems(items, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
  return items;
}

HomeMenuAction homeActionForInitialMenuItem(HomeMenuItem item) {
  switch (item) {
    case HomeMenuItem::FILE_BROWSER:
      return HomeMenuAction::BrowseFiles;
    case HomeMenuItem::RECENTS:
      return HomeMenuAction::RecentBooks;
    case HomeMenuItem::OPDS_BROWSER:
      return HomeMenuAction::OpdsBrowser;
    case HomeMenuItem::FILE_TRANSFER:
      return HomeMenuAction::FileTransfer;
    case HomeMenuItem::SETTINGS_MENU:
      return HomeMenuAction::Settings;
    case HomeMenuItem::NONE:
    default:
      return HomeMenuAction::ContinueReading;
  }
}

int findMenuActionIndex(const HomeMenuEntries& items, HomeMenuAction action) {
  for (int i = 0; i < items.size(); ++i) {
    if (items[i].action == action) {
      return i;
    }
  }
  return -1;
}

bool isMinimalTheme() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::MINIMAL;
}

bool isDashboardTheme() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::DASHBOARD;
}

bool isPersistentSplitMenuTheme(const CrossPointSettings::UI_THEME theme) {
  return theme == CrossPointSettings::UI_THEME::MARIO ||
         theme == CrossPointSettings::UI_THEME::PHOTO_ALBUM || theme == CrossPointSettings::UI_THEME::PIKACHU ||
         theme == CrossPointSettings::UI_THEME::BOOK || theme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
}

bool isSingleCardMultiBookTheme(const CrossPointSettings::UI_THEME theme) {
  return theme == CrossPointSettings::UI_THEME::MARIO ||
         theme == CrossPointSettings::UI_THEME::PHOTO_ALBUM || theme == CrossPointSettings::UI_THEME::PIKACHU;
}

bool usesMinimalHomeInteraction() { return isMinimalTheme() || isDashboardTheme(); }

bool showMinimalHomeButtonHints(const MappedInputManager& mappedInput) { return !mappedInput.hasTouch(); }

bool isAnyFrontButtonPressed(const MappedInputManager& mappedInput) {
  return mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK) ||
         mappedInput.isFrontButtonPressed(HalGPIO::BTN_CONFIRM) ||
         mappedInput.isFrontButtonPressed(HalGPIO::BTN_LEFT) || mappedInput.isFrontButtonPressed(HalGPIO::BTN_RIGHT);
}

int minimalHomeNavCount(const bool hasCurrentBook) { return hasCurrentBook ? 4 : 3; }

int minimalHomeCoverWidth(int coverHeight) {
  (void)coverHeight;
  return MinimalMetrics::homeCoverImageWidth;
}

int minimalHomeCoverHeight(int coverHeight) {
  (void)coverHeight;
  return MinimalMetrics::homeCoverImageHeight;
}

std::string minimalHomeCoverPath(const RecentBook& book, int coverHeight) {
  if (book.coverBmpPath.empty()) {
    return {};
  }
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crosspoint")
        .getAdaptiveThumbBmpPath(minimalHomeCoverWidth(coverHeight), minimalHomeCoverHeight(coverHeight));
  }
  return UITheme::getCoverThumbPath(book.coverBmpPath, minimalHomeCoverWidth(coverHeight),
                                    minimalHomeCoverHeight(coverHeight));
}

int dashboardHomeCoverWidth(int coverHeight) {
  (void)coverHeight;
  return DashboardMetrics::homeCoverImageWidth;
}

int dashboardHomeCoverHeight(int coverHeight) {
  (void)coverHeight;
  return DashboardMetrics::homeCoverImageHeight;
}

std::string dashboardHomeCoverPath(const RecentBook& book, int coverHeight) {
  if (book.coverBmpPath.empty()) {
    return {};
  }
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crosspoint")
        .getAdaptiveThumbBmpPath(dashboardHomeCoverWidth(coverHeight), dashboardHomeCoverHeight(coverHeight));
  }
  return UITheme::getCoverThumbPath(book.coverBmpPath, dashboardHomeCoverWidth(coverHeight),
                                    dashboardHomeCoverHeight(coverHeight));
}

void appendCarouselCoverStateToKey(std::string& key, const RecentBook& book) {
  key += book.path;
  key += '\0';
  key += book.coverBmpPath;
  key += '\0';

  if (book.coverBmpPath.empty()) {
    key += "0:0";
    key += '\0';
    return;
  }

  const std::string centerPath =
      UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kCenterThumbW, LyraCarouselTheme::kCenterThumbH);
  const std::string sidePath =
      UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kSideCoverW, LyraCarouselTheme::kSideCoverH);
  key += Storage.exists(centerPath.c_str()) ? '1' : '0';
  key += ':';
  key += Storage.exists(sidePath.c_str()) ? '1' : '0';
  key += '\0';

  const std::string cachePath = getRecentBookCachePath(book);
  if (!cachePath.empty()) {
    appendHashedFileStateToKey(key, cachePath + "/progress.bin");
    if (FsHelpers::hasEpubExtension(book.path) || FsHelpers::hasXtcExtension(book.path)) {
      appendHashedFileStateToKey(key, cachePath + "/stats_v5.bin");
    }
  } else {
    key += "no-cache-path";
    key += '\0';
  }
}

void appendSyncedStatsStateToKey(std::string& key) {
  FsFile dir = Storage.open("/.crosspoint/synced_stats");
  if (!dir) {
    key += "no-synced-stats";
    key += '\0';
    return;
  }

  if (!dir.isDirectory()) {
    dir.close();
    key += "synced-stats-not-dir";
    key += '\0';
    return;
  }

  char name[128];
  for (FsFile file = dir.openNextFile(); file; file = dir.openNextFile()) {
    const bool isDirectory = file.isDirectory();
    const size_t nameLen = file.getName(name, sizeof(name));
    if (!isDirectory && nameLen > 0) {
      key += name;
      key += '\0';
      file.close();
      appendHashedFileStateToKey(key, std::string("/.crosspoint/synced_stats/") + name);
      continue;
    }
    file.close();
  }
  dir.close();
}

void appendCarouselMenuStateToKey(std::string& key, const bool hasOpdsServers, const bool hasReadingStats,
                                  const bool hasBookmarks, const bool hasClippings) {
  key += hasOpdsServers ? "opds:1" : "opds:0";
  key += '\0';
  key += hasReadingStats ? "stats:1" : "stats:0";
  key += '\0';
  key += hasBookmarks ? "bookmarks:1" : "bookmarks:0";
  key += '\0';
  key += hasClippings ? "clippings:1" : "clippings:0";
  key += '\0';
}

void buildCarouselCacheKey(const std::vector<RecentBook>& recentBooks, const bool hasOpdsServers,
                           const bool hasReadingStats, const bool hasBookmarks, const bool hasClippings,
                           std::string& key, uint64_t& keyHash) {
  key.clear();
  key.reserve(512);
  // Framebuffer snapshots include both UI pixels and counter-inverted cover
  // pixels, so a Light Mode snapshot cannot be reused in Dark Mode (or vice
  // versa).
  key += SETTINGS.screenInverted ? "dark:1" : "dark:0";
  key += '\0';
  // The carousel cache stores the bottom icon row too, so menu visibility must
  // be part of the key alongside book covers/progress.
  appendCarouselMenuStateToKey(key, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
  for (const auto& book : recentBooks) {
    appendCarouselCoverStateToKey(key, book);
  }
  appendHashedFileStateToKey(key, "/.crosspoint/global_stats.bin");
  appendSyncedStatsStateToKey(key);
  keyHash = fnvHash64(key);
}

bool isCarouselCacheHeaderValid(const CarouselCacheHeader& header, uint64_t cacheKeyHash, int bookCount,
                                const GfxRenderer& renderer) {
  return header.magic == CAROUSEL_CACHE_MAGIC && header.version == CAROUSEL_CACHE_VERSION &&
         header.keyHash == cacheKeyHash && header.frameCount == bookCount &&
         header.frameBufferSize == renderer.getBufferSize() && header.screenWidth == renderer.getScreenWidth() &&
         header.screenHeight == renderer.getScreenHeight() && header.centerCoverW == LyraCarouselTheme::kCenterThumbW &&
         header.centerCoverH == LyraCarouselTheme::kCenterThumbH &&
         header.sideCoverW == LyraCarouselTheme::kSideCoverW && header.sideCoverH == LyraCarouselTheme::kSideCoverH;
}

bool readCarouselCacheHeader(FsFile& file, CarouselCacheHeader& header) {
  CarouselCacheHeader readHeader{};
  if (!serialization::tryReadPod(file, readHeader)) {
    return false;
  }
  header = readHeader;
  return true;
}

bool hasValidCarouselDiskCache(const std::vector<RecentBook>& recentBooks, const GfxRenderer& renderer,
                               const bool hasOpdsServers, const bool hasReadingStats, const bool hasBookmarks,
                               const bool hasClippings) {
  const int bookCount = static_cast<int>(recentBooks.size());
  if (bookCount <= 0) return false;

  std::string cacheKey;
  uint64_t cacheKeyHash = 0;
  buildCarouselCacheKey(recentBooks, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings, cacheKey,
                        cacheKeyHash);

  FsFile cacheFile;
  if (!Storage.openFileForRead("HOME", CAROUSEL_CACHE_PATH, cacheFile)) {
    return false;
  }

  CarouselCacheHeader header{};
  const bool readOk = readCarouselCacheHeader(cacheFile, header);
  cacheFile.close();
  return readOk && isCarouselCacheHeaderValid(header, cacheKeyHash, bookCount, renderer);
}

int getVisibleRecentBookCount(const std::vector<RecentBook>& recentBooks) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return std::min(static_cast<int>(recentBooks.size()), metrics.homeRecentBooksCount);
}

int getHomeMenuSelectionOffset(const std::vector<RecentBook>& recentBooks) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return metrics.homeContinueReadingInMenu ? 0 : getVisibleRecentBookCount(recentBooks);
}

}  // namespace

// ---------------------------------------------------------------------------
// Static carousel frame cache — survives HomeActivity re-creation so that
// returning to home (e.g. after settings) doesn't re-read covers from SD.
// Freed explicitly in onSelectBook() before entering the reader.
// ---------------------------------------------------------------------------
namespace {
class CarouselCache {
 public:
  // One frame is 48 KB on current panels. Keep it out of the C3's constrained
  // internal heap whenever PSRAM is available; the owning buffers are static
  // because this cache deliberately survives HomeActivity recreation.
  HeapByteBuffer frameStorage[HomeActivity::kCarouselFrameCount];
  uint8_t* frames[HomeActivity::kCarouselFrameCount] = {};
  int frameBookIdx[HomeActivity::kCarouselFrameCount] = {-1};
  int frameCount = 0;
  int lastCenterIdx = -1;
  std::string key;
  uint64_t keyHash = 0;

  int findFrameSlot(int bookIdx) const {
    for (int i = 0; i < HomeActivity::kCarouselFrameCount; ++i) {
      if (frameBookIdx[i] == bookIdx && frames[i] != nullptr) return i;
    }
    return -1;
  }

  void invalidate() {
    for (int i = 0; i < HomeActivity::kCarouselFrameCount; ++i) {
      frameStorage[i].reset();
      frames[i] = nullptr;
      frameBookIdx[i] = -1;
    }
    frameCount = 0;
    lastCenterIdx = -1;
    key.clear();
    keyHash = 0;
  }
};

CarouselCache gCarouselCache;
}  // namespace

static_assert(HomeActivity::kMaxCachedBooks >= LyraCarouselMetrics::values.homeRecentBooksCount,
              "kMaxCachedBooks must cover all carousel slots");

int HomeActivity::getMenuItemCount() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  int count = 4;  // File Browser, Recents, File transfer, Settings
  if (!metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    count += getVisibleRecentBookCount();
  } else if (metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    count++;  // Continue Reading menu item
  }
  if (hasOpdsServers) {
    count++;
  }
  if (hasReadingStats) {
    count++;
  }
  if (hasBookmarks || hasClippings) {
    count++;
  }
  return count;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& storedBook : books) {
    // Limit to maximum number of recent books
    if (recentBooks.size() >= maxBooks) {
      break;
    }

    RecentBook book = storedBook;
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }

    ensureReusableCoverPath(book);
    recentBooks.push_back(book);
  }
}

void HomeActivity::loadAllBookStats() {
  const auto start = millis();
  const int count = std::min(static_cast<int>(recentBooks.size()), kMaxCachedBooks);
  for (int i = 0; i < count; ++i) {
    cachedBookStats[i] = loadRecentBookStats(recentBooks[i]);
    cachedBookProgress[i] = RecentBookProgress::loadPercent(recentBooks[i]);
  }
  bookStatsCached = true;
  LOG_DBG("HOME", "carousel: cached stats/progress for %d book(s) in %lums", count, millis() - start);
}

void HomeActivity::loadRecentCovers(int coverHeight) {
  // Thumbnail generation may need a 32 KB contiguous inflate buffer. The Home
  // cover snapshot is only a redraw cache, so release it before ZIP work.
  if (coverBuffer) {
    freeCoverBuffer();
    coverRendered = false;
  }

  recentsLoading = true;
  bool showingLoading = false;
  Rect popupRect;
  auto showLoadingProgress = [&](const int value) {
    if (!showingLoading) {
      showingLoading = true;
      popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    }
    GUI.fillPopupProgress(renderer, popupRect, std::clamp(value, 0, 100));
    renderer.displayBuffer();
  };

  const bool isCarouselTheme =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const bool isMinimal = isMinimalTheme();
  const bool isDashboard = isDashboardTheme();
  const size_t recentBookCount = recentBooks.size();
  // Home only loads kMaxCachedBooks recents; fixed storage avoids an aborting std::vector allocation on low heap.
  std::array<char, kMaxCachedBooks> bookUpdated{};
  const int progressIncrement = 90 / static_cast<int>(std::max<size_t>(1, recentBookCount));

  int progress = 0;
  for (size_t bookIdx = 0; bookIdx < recentBooks.size(); ++bookIdx) {
    RecentBook& book = recentBooks[bookIdx];
    if (!Storage.exists(book.path.c_str())) {
      progress++;
      continue;
    }
    ensureReusableCoverPath(book);
    if (!book.coverBmpPath.empty()) {
      if (isCarouselTheme) {
        // For carousel: generate exact-size thumbnails for the center image rect and side slots.
        // Load the source image once even when both sizes are missing.
        const std::string centerPath = UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kCenterThumbW,
                                                                  LyraCarouselTheme::kCenterThumbH);
        const std::string sidePath = UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kSideCoverW,
                                                                LyraCarouselTheme::kSideCoverH);
        const bool centerMissing = !Storage.exists(centerPath.c_str());
        const bool sideMissing = !Storage.exists(sidePath.c_str());

        if (centerMissing || sideMissing) {
          if (FsHelpers::hasEpubExtension(book.path)) {
            Epub epub(book.path, "/.crosspoint");
            showLoadingProgress(10 + progress * progressIncrement);
            if (!epub.load(true, true, Epub::XLocationLoadMode::Skip)) {
              LOG_ERR("HOME", "carousel: failed to load EPUB cache for thumb generation: %s", book.path.c_str());
              coverRendered = false;
              requestUpdate();
              progress++;
              continue;
            }
            bool success = true;
            if (centerMissing)
              success = epub.generateThumbBmp(LyraCarouselTheme::kCenterThumbW, LyraCarouselTheme::kCenterThumbH,
                                              &renderer, SETTINGS.getReaderFontId()) &&
                        success;
            if (sideMissing)
              success = epub.generateThumbBmp(LyraCarouselTheme::kSideCoverW, LyraCarouselTheme::kSideCoverH, &renderer,
                                              SETTINGS.getReaderFontId()) &&
                        success;
            if (!success) {
              if (!epub.hasCoverImage()) markCoverMissing(book);
            } else if (bookIdx < bookUpdated.size()) {
              bookUpdated[bookIdx] = true;
            }
            coverRendered = false;
            requestUpdate();
          } else if (FsHelpers::hasXtcExtension(book.path)) {
            Xtc xtc(book.path, "/.crosspoint");
            if (xtc.load()) {
              showLoadingProgress(10 + progress * progressIncrement);
              bool success = true;
              if (centerMissing)
                success =
                    xtc.generateThumbBmp(LyraCarouselTheme::kCenterThumbW, LyraCarouselTheme::kCenterThumbH) && success;
              if (sideMissing)
                success =
                    xtc.generateThumbBmp(LyraCarouselTheme::kSideCoverW, LyraCarouselTheme::kSideCoverH) && success;
              if (success) {
                if (bookIdx < bookUpdated.size()) bookUpdated[bookIdx] = true;
              }
              coverRendered = false;
              requestUpdate();
            }
          }
        }
      } else {
        // Non-carousel: generate the active theme's thumbnail size.
        const bool supportsExactHomeThumb =
            FsHelpers::hasEpubExtension(book.path) || FsHelpers::hasXtcExtension(book.path);
        const bool useDashboardThumb = isDashboard && supportsExactHomeThumb;
        const bool useMinimalThumb = isMinimal && supportsExactHomeThumb;
        const bool useExactHomeThumb = useDashboardThumb || useMinimalThumb;
        const std::string coverPath =
            useDashboardThumb ? dashboardHomeCoverPath(book, coverHeight)
                              : (useMinimalThumb ? minimalHomeCoverPath(book, coverHeight)
                                                 : UITheme::getCoverThumbPath(book.coverBmpPath, coverHeight));
        if (coverPath.empty() || !Storage.exists(coverPath.c_str())) {
          if (FsHelpers::hasEpubExtension(book.path)) {
            Epub epub(book.path, "/.crosspoint");
            showLoadingProgress(10 + progress * progressIncrement);
            if (!epub.load(true, true, Epub::XLocationLoadMode::Skip)) {
              LOG_ERR("HOME", "failed to load EPUB cache for thumb generation: %s", book.path.c_str());
              coverRendered = false;
              requestUpdate();
              progress++;
              continue;
            }
            const bool success =
                useDashboardThumb
                    ? epub.generateAdaptiveThumbBmp(dashboardHomeCoverWidth(coverHeight),
                                                    dashboardHomeCoverHeight(coverHeight), &renderer,
                                                    SETTINGS.getReaderFontId())
                    : (useExactHomeThumb
                           ? epub.generateAdaptiveThumbBmp(minimalHomeCoverWidth(coverHeight),
                                                           minimalHomeCoverHeight(coverHeight), &renderer,
                                                           SETTINGS.getReaderFontId())
                           : epub.generateThumbBmp(0, coverHeight, &renderer, SETTINGS.getReaderFontId()));
            if (!success) {
              if (!epub.hasCoverImage()) markCoverMissing(book);
            } else if (bookIdx < bookUpdated.size()) {
              bookUpdated[bookIdx] = true;  // non-carousel path reuses same tracking
            }
            coverRendered = false;
            requestUpdate();
          } else if (FsHelpers::hasXtcExtension(book.path)) {
            Xtc xtc(book.path, "/.crosspoint");
            if (xtc.load()) {
              showLoadingProgress(10 + progress * progressIncrement);
              const bool success =
                  useDashboardThumb
                      ? xtc.generateThumbBmp(static_cast<uint16_t>(dashboardHomeCoverWidth(coverHeight)),
                                             static_cast<uint16_t>(dashboardHomeCoverHeight(coverHeight)))
                      : (useExactHomeThumb
                             ? xtc.generateThumbBmp(static_cast<uint16_t>(minimalHomeCoverWidth(coverHeight)),
                                                    static_cast<uint16_t>(minimalHomeCoverHeight(coverHeight)))
                             : xtc.generateThumbBmp(coverHeight));
              if (success) {
                if (bookIdx < bookUpdated.size()) bookUpdated[bookIdx] = true;
              }
              coverRendered = false;
              requestUpdate();
            }
          }
        }
      }
    }
    progress++;
  }

  recentsLoaded = true;
  recentsLoading = false;

  // Re-render only the affected slots rather than rebuilding the entire cache.
  if (isCarouselTheme) {
    bool anyUpdated = false;
    for (int i = 0; i < static_cast<int>(recentBooks.size()); ++i) {
      if (static_cast<size_t>(i) >= bookUpdated.size() || !bookUpdated[i]) continue;
      anyUpdated = true;
      if (carouselFramesReady) {
        // Only re-render the slot holding this book; books outside the window
        // will be picked up by updateSlidingWindowCache on next navigation.
        const int slot = gCarouselCache.findFrameSlot(i);
        if (slot >= 0) renderCarouselFrame(i, slot);
      }
    }
    if (anyUpdated) {
      if (!carouselFramesReady) {
        // Cover assets changed before the carousel cache was initialised, so
        // any existing SD snapshot may still contain placeholder frames.
        // Force a rebuild from the fresh thumbs instead of reusing stale
        // `home_carousel_cache.bin` content keyed only by book order/layout.
        if (Storage.exists(CAROUSEL_CACHE_PATH)) {
          Storage.remove(CAROUSEL_CACHE_PATH);
        }
        if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
          Storage.remove(CAROUSEL_CACHE_TMP_PATH);
        }
        preRenderCarouselFrames();
      } else {
        // The live carousel frames are already updated above. Keep Home
        // responsive by invalidating any stale SD snapshot instead of
        // rewriting all 5 frames synchronously on this return-to-Home path.
        if (Storage.exists(CAROUSEL_CACHE_PATH)) {
          Storage.remove(CAROUSEL_CACHE_PATH);
        }
        if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
          Storage.remove(CAROUSEL_CACHE_TMP_PATH);
        }
      }
      requestUpdate();
    }
  }
}

void HomeActivity::onEnter() {
  Activity::onEnter();
  // Network screens release the SD fonts, and with them an SD-card Indic UI
  // fallback; reload so the language's menus come back after them.
  if (I18N.isShowingFallbackStrings()) sdFontSystem.ensureLoaded(renderer);

  hasOpdsServers = OPDS_STORE.hasServers();
  const bool isCarouselTheme =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;

  // Check if any books have bookmarks (directory scan only, no file parsing)
  hasBookmarks = BookmarkStore::hasAnyBookmarks();
  hasClippings = ClippingStore::hasAnyClippings();

  selectorIndex = 0;
  lastCarouselBookIndex = 0;
  lastHomeMenuIndex = 0;
  carouselCoverTouchDownIndex = -1;
  carouselCoverTouchDownWasSelected = false;
  carouselMenuTouchDownIndex = -1;
  minimalMenuOpen = false;
  minimalSuppressInitialFrontRelease = usesMinimalHomeInteraction();
  backPressSeen = false;
  minimalMenuIndex = 0;
  minimalHomeNavIndex = -1;
  carouselFramesReady = false;
  carouselWarmupPending = isCarouselTheme;
  welcomeStep = BaseTheme::consumeVersionGuideFlag("/.crosspoint/welcomed_ver.txt") ? 1 : 0;
  showingThemeNavGuide = (welcomeStep == 0) && consumeThemeChangedGuide(SETTINGS.uiTheme);
  themeGuideConfirmPressed = false;
  themeGuideBackPressed = false;
  setupRowIndex = 0;
  setupWifiSaved = false;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int recentBooksToLoad =
      std::min(kMaxCachedBooks, std::max(metrics.homeRecentBooksCount, HOME_BOOK_SWAP_RECENT_COUNT));
  RECENT_BOOKS.ensureLoaded();
  loadRecentBooks(recentBooksToLoad);

  const auto selectInitialBook = [this, &metrics](const std::string& path) {
    if (path.empty()) {
      return false;
    }

    for (int i = 0; i < static_cast<int>(recentBooks.size()); ++i) {
      if (recentBooks[i].path == path) {
        if (metrics.homeRecentBooksCount == 1 && i > 0) {
          std::rotate(recentBooks.begin(), recentBooks.begin() + i, recentBooks.end());
          selectorIndex = 0;
          lastCarouselBookIndex = 0;
        } else {
          selectorIndex = i;
          lastCarouselBookIndex = i;
        }
        return true;
      }
    }
    return false;
  };

  if (!selectInitialBook(initialBookPath)) {
    selectInitialBook(APP_STATE.openEpubPath);
  }

  globalStats = GlobalReadingStats::load();
  showAllDevicesStats = GlobalReadingStats::hasSyncedStats();
  allDevicesGlobalStats = showAllDevicesStats ? GlobalReadingStats::loadAggregated(globalStats) : globalStats;
  if (isCarouselTheme || metrics.homeRecentBooksCount > 1) {
    loadAllBookStats();
  }
  updateHighlightedBookContext(false);

  if (initialMenuItem != HomeMenuItem::NONE && initialMenuItem != HomeMenuItem::SETTINGS_MENU && !showingThemeNavGuide) {
    const bool includeContinueReading = metrics.homeContinueReadingInMenu && !recentBooks.empty();
    const auto menuItems = buildSelectableHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings,
                                                        includeContinueReading);
    const int menuIndex = findMenuActionIndex(menuItems, homeActionForInitialMenuItem(initialMenuItem));
    if (menuIndex >= 0) {
      selectorIndex = getHomeMenuSelectionOffset(recentBooks) + menuIndex;
      lastHomeMenuIndex = menuIndex;
    }
  } else {
    // Unified initial focus across ALL themes: start cleanly on "Browse Files" (index 0), never on Settings!
    lastHomeMenuIndex = 0;
    splitTopBookFocused = false;
    selectorIndex = getHomeMenuSelectionOffset(recentBooks);
  }

  if (isCarouselTheme &&
      hasValidCarouselDiskCache(recentBooks, renderer, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings)) {
    preRenderCarouselFrames(false);
  }

  requestUpdate();
}

int HomeActivity::getHighlightedBookIndex() const {
  if (recentBooks.empty()) {
    return -1;
  }

  const int visibleBookCount = getVisibleRecentBookCount();
  if (isPersistentSplitMenuTheme(static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme))) {
    return std::clamp(lastCarouselBookIndex, 0, visibleBookCount - 1);
  }
  const int highlightedBookIdx = (selectorIndex < visibleBookCount) ? selectorIndex : lastCarouselBookIndex;
  return std::clamp(highlightedBookIdx, 0, visibleBookCount - 1);
}

int HomeActivity::getVisibleRecentBookCount() const { return ::getVisibleRecentBookCount(recentBooks); }

bool HomeActivity::canSwapHomeBook() const {
  return UITheme::getInstance().getMetrics().homeRecentBooksCount == 1 && recentBooks.size() > 1;
}

void HomeActivity::showNextRecentBookOnHome() {
  if (!canSwapHomeBook()) {
    return;
  }

  std::rotate(recentBooks.begin(), recentBooks.begin() + 1, recentBooks.end());
  selectorIndex = 0;
  lastCarouselBookIndex = 0;
  bookStatsCached = false;
  updateHighlightedBookContext();
  invalidateCoverCache();
  requestUpdate();
}

std::string HomeActivity::getCurrentBookPath() const {
  const int idx = getHighlightedBookIndex();
  return idx >= 0 ? recentBooks[idx].path : std::string{};
}

std::string HomeActivity::getCurrentBookTitle() const {
  const int idx = getHighlightedBookIndex();
  return idx >= 0 ? recentBooks[idx].title : std::string{};
}

std::unique_ptr<Activity> HomeActivity::createFrontlightReadingStatsActivity() {
  const std::string path = APP_STATE.openEpubPath;
  const bool validEpub = FsHelpers::hasEpubExtension(path) && Storage.exists(path.c_str());
  std::string title = tr(STR_READING_STATS);
  float progress = -1.0f;
  if (validEpub) {
    const auto recent = std::find_if(recentBooks.begin(), recentBooks.end(),
                                     [&path](const RecentBook& book) { return book.path == path; });
    if (recent != recentBooks.end()) {
      title = recent->title;
      progress = RecentBookProgress::loadCachedEpubPercent(*recent);
    } else {
      const size_t slash = path.find_last_of('/');
      title = slash == std::string::npos ? path : path.substr(slash + 1);
    }
  }
  const std::string cachePath = validEpub ? Epub::cachePathForFilePath(path, "/.crosspoint") : std::string{};
  const BookReadingStats bookStats = validEpub ? BookReadingStats::load(cachePath) : BookReadingStats{};
  const GlobalReadingStats deviceStats = GlobalReadingStats::load();
  if (GlobalReadingStats::hasSyncedStats()) {
    return makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, cachePath, bookStats, progress, false, 0,
                                                deviceStats, GlobalReadingStats::loadAggregated(deviceStats));
  }
  return makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, cachePath, bookStats, progress, false, 0,
                                              deviceStats);
}

void HomeActivity::onFrontlightPanelClosed() {
  globalStats = GlobalReadingStats::load();
  showAllDevicesStats = GlobalReadingStats::hasSyncedStats();
  allDevicesGlobalStats = showAllDevicesStats ? GlobalReadingStats::loadAggregated(globalStats) : globalStats;
  bookStatsCached = false;
  updateHighlightedBookContext();
  requestUpdate();
}

bool HomeActivity::handleFrontlightPanelResult(const FrontlightPanelResult& result) {
  if (result.bookPath.empty() || result.action == FrontlightPanelAction::None) return false;
  if (result.action != FrontlightPanelAction::SyncProgress &&
      result.action != FrontlightPanelAction::NearbyPositionSync &&
      result.action != FrontlightPanelAction::SendNearbyBook) {
    return false;
  }

  PendingOverlayResume resume;
  resume.origin = PendingOverlayOrigin::Home;
  resume.overlay = PendingOverlayType::FrontlightDrawer;
  resume.selectedIndex = result.state.selectedAction;
  resume.bookPath = result.bookPath;
  resume.returnHomeAfterReaderFlow = result.action == FrontlightPanelAction::NearbyPositionSync;
  if (result.action == FrontlightPanelAction::SyncProgress) {
    if (KOREADER_STORE.hasCredentials()) APP_STATE.setPendingOverlayResume(resume);
    return startGlobalSyncProgress();
  }
  if (result.action == FrontlightPanelAction::NearbyPositionSync) {
    activityManager.goToReaderAndRunMenuAction(result.bookPath,
                                               static_cast<uint8_t>(EpubReaderMenuAction::NEARBY_POSITION_SYNC));
    APP_STATE.setPendingOverlayResume(std::move(resume));
    return true;
  }
  if (!activityManager.goToNearbyBookSend(result.bookPath, false)) return false;
  APP_STATE.setPendingOverlayResume(std::move(resume));
  return true;
}

void HomeActivity::updateHighlightedBookContext(const bool allowEpubLoad) {
  currentBookStats = BookReadingStats{};
  currentBookProgressPercent = -1.0f;
  currentBookChapterTitle.clear();

  const int idx = getHighlightedBookIndex();
  const bool useCachedStats = idx >= 0 && bookStatsCached && idx < kMaxCachedBooks;
  if (idx >= 0) {
    const RecentBook& book = recentBooks[idx];
    const bool isEpub = FsHelpers::hasEpubExtension(book.path);
    const bool loadChapterTitle = isDashboardTheme();
    if (useCachedStats) {
      currentBookStats = cachedBookStats[idx];
      currentBookProgressPercent = cachedBookProgress[idx];
      if (allowEpubLoad && loadChapterTitle && isEpub) {
        loadEpubHighlightedContext(book, false, true, nullptr, &currentBookChapterTitle);
      }
    } else {
      currentBookStats = loadRecentBookStats(book);
      if (isEpub && allowEpubLoad) {
        loadEpubHighlightedContext(book, true, loadChapterTitle, &currentBookProgressPercent, &currentBookChapterTitle);
      } else if (!isEpub) {
        currentBookProgressPercent = RecentBookProgress::loadPercent(book);
      } else {
        currentBookProgressPercent = RecentBookProgress::loadCachedEpubPercent(book);
      }
      if (loadChapterTitle && !isEpub) {
        currentBookChapterTitle.clear();
      }
    }
  }

  hasReadingStats = hasAnyBookStats(currentBookStats) || hasAnyGlobalStats(globalStats) ||
                    (showAllDevicesStats && hasAnyGlobalStats(allDevicesGlobalStats));
}

void HomeActivity::onExit() {
  Activity::onExit();

  carouselMenuTouchDownIndex = -1;
  freeCoverBuffer();
  gCarouselCache.invalidate();
  freeCarouselFrames();
  carouselWarmupPending = false;
}

bool HomeActivity::storeCoverBuffer() {
  // render() must have already set the cover rect; without it we'd be back to
  // cloning the whole framebuffer.
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  if (ESP.getFreeHeap() < needed || ESP.getMaxAllocHeap() < needed) {
    LOG_DBG("HOME", "Skipping cover buffer cache (%zu bytes, free=%u, maxAlloc=%u)", needed, ESP.getFreeHeap(),
            ESP.getMaxAllocHeap());
    return false;
  }
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  coverBufferInverted = SETTINGS.screenInverted != 0;
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::invalidateCoverCache() {
  coverRendered = false;
  freeCoverBuffer();
}

void HomeActivity::invalidatePolarityMismatchedCaches() {
  const bool darkModeEnabled = SETTINGS.screenInverted != 0;
  if (coverBufferStored && coverBufferInverted != darkModeEnabled) {
    invalidateCoverCache();
  }
  if (carouselFramesReady && carouselFramesInverted != darkModeEnabled) {
    freeCarouselFrames();
    gCarouselCache.invalidate();
    carouselWarmupPending = true;
  }
}

void HomeActivity::freeCarouselFrames() {
  // Instance pointers are aliases into the static cache — do not free here.
  for (int i = 0; i < kCarouselFrameCount; ++i) carouselFrames[i] = nullptr;
  carouselFramesReady = false;
}

bool HomeActivity::allocateCarouselFrameSlots(int targetFrameCount) {
  const size_t bufferSize = renderer.getBufferSize();
  const bool usePsram = psramHeapAvailable();
  int frameCount = 0;
  for (int attemptFrameCount = targetFrameCount; attemptFrameCount >= 1; --attemptFrameCount) {
    bool allocFailed = false;
    for (int i = 0; i < attemptFrameCount; ++i) {
      // This is a full framebuffer-sized cache, too large for stack/static
      // storage. PSRAM keeps the X4 Pro reader-exit path from fragmenting its
      // internal heap; C3 continues to use the guarded default heap path.
      auto frame = usePsram ? makePsramByteBufferNoThrow(bufferSize) : makeHeapByteBufferNoThrow(bufferSize);
      if (!frame) {
        LOG_ERR("HOME", "preRenderCarouselFrames: malloc failed for frame %d while allocating %d frame(s)", i,
                attemptFrameCount);
        allocFailed = true;
        break;
      }
      if (!usePsram && !hasHeapForCarouselFrameCache()) {
        LOG_INF("HOME", "carousel: low heap after frame cache alloc (%u free, %u maxAlloc); skipping cache",
                ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        allocFailed = true;
        break;
      }
      gCarouselCache.frameStorage[i] = std::move(frame);
      gCarouselCache.frames[i] = gCarouselCache.frameStorage[i].get();
      gCarouselCache.frameBookIdx[i] = -1;
    }

    if (!allocFailed) {
      frameCount = attemptFrameCount;
      break;
    }

    for (int i = 0; i < attemptFrameCount; ++i) {
      gCarouselCache.frameStorage[i].reset();
      gCarouselCache.frames[i] = nullptr;
      gCarouselCache.frameBookIdx[i] = -1;
    }
  }

  if (frameCount == 0) {
    gCarouselCache.invalidate();
    return false;
  }

  gCarouselCache.frameCount = frameCount;
  LOG_INF("HOME", "carousel: frame cache capacity %d/%d (%s)", frameCount, targetFrameCount,
          usePsram ? "PSRAM" : "internal heap");
  return true;
}

void HomeActivity::renderCarouselFrameToCurrentBuffer(int bookIdx, BookReadingStats* outStats,
                                                      float* outProgressPercent, bool* outUsedCachedStats) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const int bookCount = static_cast<int>(recentBooks.size());
  bool dummy1 = false, dummy2 = false, dummy3 = false;
  BookReadingStats frameStats;
  const BookReadingStats* frameStatsPtr = nullptr;
  float frameProgressPercent = -1.0f;
  bool usedCachedStats = false;

  if (bookIdx >= 0 && bookIdx < bookCount) {
    if (bookStatsCached && bookIdx < kMaxCachedBooks) {
      usedCachedStats = true;
      frameStats = cachedBookStats[bookIdx];
      frameProgressPercent = cachedBookProgress[bookIdx];
    } else {
      frameStats = loadRecentBookStats(recentBooks[bookIdx]);
      frameProgressPercent = RecentBookProgress::loadPercent(recentBooks[bookIdx]);
    }
    if (hasAnyBookStats(frameStats)) frameStatsPtr = &frameStats;
  }

  LyraCarouselTheme::setPreRenderIndex(bookIdx);
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding}, nullptr);
  GUI.drawRecentBookCover(
      renderer, Rect{0, metrics.homeTopPadding, pageWidth, metrics.homeCoverTileHeight}, recentBooks, bookCount, dummy1,
      dummy2, dummy3, []() { return true; }, frameStatsPtr, frameProgressPercent);

  const bool frameHasReadingStats = hasAnyBookStats(frameStats) || hasAnyGlobalStats(globalStats) ||
                                    (showAllDevicesStats && hasAnyGlobalStats(allDevicesGlobalStats));
  const auto menuItems = buildHomeMenuItems(hasOpdsServers, frameHasReadingStats, hasBookmarks, hasClippings);
  GUI.drawButtonMenu(
      renderer,
      Rect{0, metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.verticalSpacing, pageWidth,
           pageHeight - (metrics.headerHeight + metrics.homeTopPadding + metrics.verticalSpacing * 2 +
                         metrics.buttonHintsHeight)},
      static_cast<int>(menuItems.size()), -1, [&menuItems](int index) { return menuItems[index].label; },
      [&menuItems](int index) { return menuItems[index].icon; });

  const auto labels = mappedInput.mapLabels(tr(STR_READ), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  if (outStats) *outStats = frameStats;
  if (outProgressPercent) *outProgressPercent = frameProgressPercent;
  if (outUsedCachedStats) *outUsedCachedStats = usedCachedStats;
}

bool HomeActivity::buildCarouselCacheFile(const std::string& cacheKey, uint64_t cacheKeyHash, int bookCount,
                                          bool showProgressPopup) {
  (void)cacheKey;
  uint8_t* frameBuffer = renderer.getFrameBuffer();
  if (!frameBuffer || bookCount <= 0) return false;

  Storage.mkdir("/.crosspoint");
  if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
  }

  FsFile file;
  if (!Storage.openFileForWrite("HOME", CAROUSEL_CACHE_TMP_PATH, file)) {
    return false;
  }

  const CarouselCacheHeader header = {
      CAROUSEL_CACHE_MAGIC,
      CAROUSEL_CACHE_VERSION,
      static_cast<uint16_t>(bookCount),
      static_cast<uint32_t>(renderer.getBufferSize()),
      cacheKeyHash,
      static_cast<uint16_t>(renderer.getScreenWidth()),
      static_cast<uint16_t>(renderer.getScreenHeight()),
      static_cast<uint16_t>(LyraCarouselTheme::kCenterThumbW),
      static_cast<uint16_t>(LyraCarouselTheme::kCenterThumbH),
      static_cast<uint16_t>(LyraCarouselTheme::kSideCoverW),
      static_cast<uint16_t>(LyraCarouselTheme::kSideCoverH),
  };
  if (!serialization::tryWritePod(file, header)) {
    file.close();
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to write SD cache header");
    return false;
  }

  const auto start = millis();
  Rect popupRect{};
  uint8_t* progressFrameBuffer = nullptr;
  const size_t bufferSize = renderer.getBufferSize();
  if (showProgressPopup) {
    progressFrameBuffer = static_cast<uint8_t*>(malloc(bufferSize));
    if (!progressFrameBuffer) {
      LOG_ERR("HOME", "carousel: failed to allocate progress overlay buffer");
      showProgressPopup = false;
    } else {
      popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
      GUI.fillPopupProgress(renderer, popupRect, 0);
      memcpy(progressFrameBuffer, frameBuffer, bufferSize);
    }
  }
  bool writeFailed = false;
  for (int i = 0; i < bookCount; ++i) {
    const int cachedSlot = gCarouselCache.findFrameSlot(i);
    if (cachedSlot >= 0 && carouselFrames[cachedSlot]) {
      memcpy(frameBuffer, carouselFrames[cachedSlot], renderer.getBufferSize());
    } else {
      renderCarouselFrameToCurrentBuffer(i, nullptr, nullptr, nullptr);
    }
    if (file.write(frameBuffer, renderer.getBufferSize()) != renderer.getBufferSize()) {
      writeFailed = true;
      break;
    }
    if (showProgressPopup) {
      memcpy(frameBuffer, progressFrameBuffer, bufferSize);
      GUI.fillPopupProgress(renderer, popupRect, ((i + 1) * 100) / bookCount);
    }
  }

  const bool syncOk = file.sync();
  file.close();

  if (writeFailed || !syncOk) {
    free(progressFrameBuffer);
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to write SD cache snapshot");
    return false;
  }

  if (Storage.exists(CAROUSEL_CACHE_PATH)) {
    Storage.remove(CAROUSEL_CACHE_PATH);
  }
  if (!Storage.rename(CAROUSEL_CACHE_TMP_PATH, CAROUSEL_CACHE_PATH)) {
    free(progressFrameBuffer);
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to promote SD cache snapshot");
    return false;
  }

  free(progressFrameBuffer);
  LOG_DBG("HOME", "carousel: built SD cache for %d book(s) in %lums", bookCount, millis() - start);
  return true;
}

bool HomeActivity::loadCarouselFrameFromDisk(uint64_t cacheKeyHash, int bookCount, int bookIdx, int slotIdx) {
  if (slotIdx < 0 || slotIdx >= kCarouselFrameCount || !gCarouselCache.frames[slotIdx] || bookIdx < 0 ||
      bookIdx >= bookCount) {
    return false;
  }

  FsFile file;
  if (!Storage.openFileForRead("HOME", CAROUSEL_CACHE_PATH, file)) {
    return false;
  }

  CarouselCacheHeader header{};
  if (!readCarouselCacheHeader(file, header) ||
      !isCarouselCacheHeaderValid(header, cacheKeyHash, bookCount, renderer)) {
    file.close();
    return false;
  }

  const size_t frameOffset = sizeof(CarouselCacheHeader) + static_cast<size_t>(bookIdx) * renderer.getBufferSize();
  if (!file.seek(frameOffset)) {
    file.close();
    return false;
  }
  const size_t expectedBytes = renderer.getBufferSize();
  size_t totalBytesRead = 0;
  while (totalBytesRead < expectedBytes) {
    const int bytesRead = file.read(gCarouselCache.frames[slotIdx] + totalBytesRead, expectedBytes - totalBytesRead);
    if (bytesRead <= 0) {
      break;
    }
    totalBytesRead += static_cast<size_t>(bytesRead);
  }
  file.close();
  if (totalBytesRead != expectedBytes) {
    LOG_ERR("HOME", "carousel: short read for slot %d (%zu/%zu bytes)", slotIdx, totalBytesRead, expectedBytes);
    return false;
  }

  gCarouselCache.frameBookIdx[slotIdx] = bookIdx;
  carouselFrames[slotIdx] = gCarouselCache.frames[slotIdx];
  return true;
}

int HomeActivity::chooseCarouselEvictionSlot(int centerIdx, int bookCount, std::optional<int> protectedBookIdx) const {
  for (int i = 0; i < kCarouselFrameCount; ++i) {
    if (gCarouselCache.frames[i] && gCarouselCache.frameBookIdx[i] < 0) {
      return i;
    }
  }

  int evictSlot = -1;
  int maxDist = -1;
  for (int i = 0; i < kCarouselFrameCount; ++i) {
    if (!gCarouselCache.frames[i]) continue;
    const int cachedBookIdx = gCarouselCache.frameBookIdx[i];
    if (protectedBookIdx.has_value() && cachedBookIdx == protectedBookIdx.value()) continue;
    const int diff = std::abs(cachedBookIdx - centerIdx);
    const int dist = std::min(diff, bookCount - diff);
    if (dist > maxDist) {
      maxDist = dist;
      evictSlot = i;
    }
  }
  return evictSlot;
}

bool HomeActivity::preRenderCarouselFrames(bool showProgressPopup) {
  const int bookCount = static_cast<int>(recentBooks.size());
  if (bookCount == 0) return false;
  bool showedProgressPopup = false;

  // Build cache key from book paths plus thumb-asset availability so we don't
  // reuse a stale snapshot built before carousel-sized thumbs existed.
  std::string newKey;
  uint64_t newKeyHash = 0;
  buildCarouselCacheKey(recentBooks, hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings, newKey, newKeyHash);

  // Cache hit: same books in same order — reuse without any SD reads
  if (newKey == gCarouselCache.key && gCarouselCache.frameCount > 0) {
    for (int i = 0; i < gCarouselCache.frameCount; ++i) carouselFrames[i] = gCarouselCache.frames[i];
    carouselFramesReady = true;
    carouselFramesInverted = SETTINGS.screenInverted != 0;
    coverRendered = false;
    coverBufferStored = false;
    return false;
  }

  // Cache miss: free old cache and re-render
  if (!renderer.getFrameBuffer()) return false;
  freeCoverBuffer();  // reclaim 48KB before allocating frames
  gCarouselCache.invalidate();

  const int targetFrameCount = std::min(bookCount, kCarouselFrameCount);
  bool diskCacheValid = false;
  FsFile cacheFile;
  if (Storage.openFileForRead("HOME", CAROUSEL_CACHE_PATH, cacheFile)) {
    CarouselCacheHeader header{};
    const bool readOk = readCarouselCacheHeader(cacheFile, header);
    cacheFile.close();
    diskCacheValid = readOk && isCarouselCacheHeaderValid(header, newKeyHash, bookCount, renderer);
  }

  if (!allocateCarouselFrameSlots(targetFrameCount)) {
    return showedProgressPopup;
  }

  // Keep only the current frame in RAM; adjacent frames come from the SD
  // snapshot on demand instead of occupying another framebuffer-sized slot.
  const int selectedBookIdx = (selectorIndex < bookCount) ? selectorIndex : lastCarouselBookIndex;
  const int initialBookIdx = (selectedBookIdx >= 0 && selectedBookIdx < bookCount) ? selectedBookIdx : 0;
  auto loadOrRender = [&](int bookIdx, int slot) {
    if (!diskCacheValid || !loadCarouselFrameFromDisk(newKeyHash, bookCount, bookIdx, slot)) {
      renderCarouselFrame(bookIdx, slot);
    }
  };
  loadOrRender(initialBookIdx, 0);
  gCarouselCache.lastCenterIdx = initialBookIdx;

  if (gCarouselCache.frameCount >= 2 && bookCount >= 2) {
    const int nextIdx = (initialBookIdx + 1) % bookCount;
    loadOrRender(nextIdx, 1);
  }

  if (gCarouselCache.frameCount >= 3 && bookCount >= 3) {
    const int prevIdx = (initialBookIdx + bookCount - 1) % bookCount;
    loadOrRender(prevIdx, 2);
  }

  const bool hasFullFrameCache = gCarouselCache.frameCount >= targetFrameCount;
  gCarouselCache.key = newKey;
  gCarouselCache.keyHash = diskCacheValid ? newKeyHash : 0;
  carouselFramesReady = true;
  carouselFramesInverted = SETTINGS.screenInverted != 0;
  coverRendered = false;
  coverBufferStored = false;

  // Persist the freshly-rendered carousel snapshot back to SD after Home is
  // already visible so later reader->Home returns and carousel navigation can
  // bootstrap from disk instead of live-rendering covers again.
  if (!diskCacheValid && gCarouselCache.frameCount > 0) {
    if (hasFullFrameCache) {
      const bool cacheBuilt = buildCarouselCacheFile(newKey, newKeyHash, bookCount, showProgressPopup);
      if (cacheBuilt) {
        gCarouselCache.keyHash = newKeyHash;
        showedProgressPopup = true;
      }
    } else {
      LOG_INF("HOME", "carousel: skipping SD cache build in degraded frame cache mode");
    }
  }
  return showedProgressPopup;
}

void HomeActivity::loop() {
  if (quickActionsLongPowerHandled) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Power)) {
      quickActionsLongPowerHandled = false;
    }
    return;
  }

  if (SETTINGS.longPwrBtn == CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS &&
      mappedInput.isPressed(MappedInputManager::Button::Power) &&
      mappedInput.getHeldTime() >= SETTINGS.getPowerButtonLongPressDuration()) {
    quickActionsLongPowerHandled = true;
    handleShortcutAction(CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS);
    return;
  }

  if (quickActionsPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;

  if (showingThemeNavGuide) {
    // Require a fresh Confirm or Back press+release so stale Back release from Settings never auto-closes!
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      themeGuideConfirmPressed = true;
    } else if (themeGuideConfirmPressed && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      showingThemeNavGuide = false;
      themeGuideConfirmPressed = false;
      themeGuideBackPressed = false;
      initialRefreshMode = HalDisplay::FAST_REFRESH;
      requestUpdate();
    } else if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      themeGuideBackPressed = true;
    } else if (themeGuideBackPressed && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      disableThemeChangedGuideForTheme(SETTINGS.uiTheme);
      showingThemeNavGuide = false;
      themeGuideConfirmPressed = false;
      themeGuideBackPressed = false;
      initialRefreshMode = HalDisplay::FAST_REFRESH;
      requestUpdate();
    }
    return;
  }

  if (welcomeStep > 0) {
    auto finishFirstSetup = [this](bool applyChanges) {
      if (applyChanges) {
        SETTINGS.saveToFile();
        UITheme::getInstance().reload();
        invalidateCoverCache();
        gCarouselCache.invalidate();
        freeCarouselFrames();
        carouselFramesReady = false;
        selectorIndex = 0;
        initialRefreshMode = HalDisplay::HALF_REFRESH;
      }
      saveExplainedThemeId(SETTINGS.uiTheme);
      welcomeStep = 0;
      requestUpdate();
    };

    const bool backRel = mappedInput.wasReleased(MappedInputManager::Button::Back);
    const bool okRel = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
    const bool leftRel = mappedInput.wasReleased(MappedInputManager::Button::Left);
    const bool rightRel = mappedInput.wasReleased(MappedInputManager::Button::Right);
    const bool upRel = mappedInput.wasReleased(MappedInputManager::Button::Up);
    const bool downRel = mappedInput.wasReleased(MappedInputManager::Button::Down);

    if (welcomeStep == 1) {
      // Step 1: Hello & Welcome
      if (backRel) {
        finishFirstSetup(false);
      } else if (okRel || rightRel || downRel) {
        welcomeStep = 2;
        requestUpdate();
      }
      return;
    }

    if (welcomeStep == 2) {
      // Step 2: Your Name (Status Name)
      if (backRel) {
        welcomeStep = 1;
        requestUpdate();
      } else if (rightRel || downRel) {
        welcomeStep = 3;
        requestUpdate();
      } else if (okRel) {
        startActivityForResult(std::make_unique<KeyboardEntryActivity>(
                                   renderer, mappedInput, "Your Name", SETTINGS.statusBarName,
                                   sizeof(SETTINGS.statusBarName) - 1, InputType::Text),
                               [this](const ActivityResult& result) {
                                 if (!result.isCancelled) {
                                   const auto& kb = std::get<KeyboardResult>(result.data);
                                   strncpy(SETTINGS.statusBarName, kb.text.c_str(), sizeof(SETTINGS.statusBarName) - 1);
                                   SETTINGS.statusBarName[sizeof(SETTINGS.statusBarName) - 1] = '\0';
                                 }
                                 requestUpdate();
                               });
      }
      return;
    }

    if (welcomeStep == 3) {
      // Step 3: Choose Your Theme
      if (backRel) {
        welcomeStep = 2;
        requestUpdate();
      } else if (leftRel || upRel) {
        do {
          SETTINGS.uiTheme =
              static_cast<uint8_t>((static_cast<int>(SETTINGS.uiTheme) + CrossPointSettings::UI_THEME_COUNT - 1) %
                                   CrossPointSettings::UI_THEME_COUNT);
        } while (SETTINGS.uiTheme == CrossPointSettings::UI_THEME::LYRA_3_COVERS);
        requestUpdate();
      } else if (rightRel || downRel) {
        do {
          SETTINGS.uiTheme =
              static_cast<uint8_t>((static_cast<int>(SETTINGS.uiTheme) + 1) % CrossPointSettings::UI_THEME_COUNT);
        } while (SETTINGS.uiTheme == CrossPointSettings::UI_THEME::LYRA_3_COVERS);
        requestUpdate();
      } else if (okRel) {
        welcomeStep = 4;
        setupRowIndex = 0;
        requestUpdate();
      }
      return;
    }

    if (welcomeStep == 4) {
      // Step 4: Reading Font & Size (with Live Preview)
      if (backRel) {
        welcomeStep = 3;
        requestUpdate();
      } else if (upRel || downRel) {
        setupRowIndex = (setupRowIndex == 0) ? 1 : 0;
        requestUpdate();
      } else if (leftRel || rightRel) {
        const int delta = rightRel ? 1 : -1;
        if (setupRowIndex == 0) {
          SETTINGS.sdFontFamilyName[0] = '\0';
          SETTINGS.fontFamily = static_cast<uint8_t>(
              (static_cast<int>(SETTINGS.fontFamily) + delta + CrossPointSettings::FONT_FAMILY_COUNT) %
              CrossPointSettings::FONT_FAMILY_COUNT);
        } else {
          SETTINGS.changeReaderFontSize(delta > 0);
        }
        requestUpdate();
      } else if (okRel) {
        welcomeStep = 5;
        requestUpdate();
      }
      return;
    }

    if (welcomeStep == 5) {
      // Step 5: Connect Wi-Fi (Optional)
      if (backRel) {
        welcomeStep = 4;
        requestUpdate();
      } else if (rightRel || downRel) {
        welcomeStep = 6;
        requestUpdate();
      } else if (okRel) {
        startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, false),
                               [this](const ActivityResult& result) {
                                 if (!result.isCancelled) setupWifiSaved = true;
                                 SETTINGS.saveToFile();
#ifndef SIMULATOR
                                 if (WiFi.getMode() != WIFI_MODE_NULL) {
                                   WiFi.disconnect(false);
                                   delay(30);
                                   WiFi.mode(WIFI_OFF);
                                 }
#endif
                                 requestUpdate();
                               });
      }
      return;
    }

    // Step 6: All Ready!
    if (backRel) {
      welcomeStep = 5;
      requestUpdate();
    } else if (okRel || rightRel) {
      finishFirstSetup(true);
    }
    return;
  }

  if (usesMinimalHomeInteraction()) {
    const int pressedFrontButton = mappedInput.getPressedFrontButton();
    const int releasedFrontButton = mappedInput.getReleasedFrontButton();

    if (minimalSuppressInitialFrontRelease) {
      if (releasedFrontButton >= 0) {
        minimalSuppressInitialFrontRelease = false;
        return;
      }
      if (isAnyFrontButtonPressed(mappedInput)) {
        return;
      }
      minimalSuppressInitialFrontRelease = false;
    }

    if (homeBookSwapLongPressHandled) {
      if (releasedFrontButton == HalGPIO::BTN_BACK || !mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK)) {
        homeBookSwapLongPressHandled = false;
      }
      return;
    }

    if (minimalMenuOpen) {
      const auto menuItems = buildMinimalMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
      const int menuCount = static_cast<int>(menuItems.size());
      if (menuCount <= 0) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }

      if (minimalMenuIndex >= menuCount) {
        minimalMenuIndex = menuCount - 1;
      }

      auto activateMinimalMenuAction = [this, &menuItems]() {
        switch (menuItems[minimalMenuIndex].action) {
          case HomeMenuAction::BrowseFiles:
            onFileBrowserOpen();
            break;
          case HomeMenuAction::RecentBooks:
            onRecentsOpen();
            break;
          case HomeMenuAction::OpdsBrowser:
            onOpdsBrowserOpen();
            break;
          case HomeMenuAction::ReadingStats:
            onReadingStatsOpen();
            break;
          case HomeMenuAction::Bookmarks:
            onSavedItemsOpen();
            break;
          case HomeMenuAction::FileTransfer:
            onFileTransferOpen();
            break;
          case HomeMenuAction::ContinueReading:
          case HomeMenuAction::Settings:
            break;
        }
      };

      int touchedMenuIndex = -1;
      if (mappedInput.wasItemTouchedDown(touchedMenuIndex) && touchedMenuIndex >= 0 && touchedMenuIndex < menuCount) {
        if (minimalMenuIndex != touchedMenuIndex) {
          minimalMenuIndex = touchedMenuIndex;
          requestUpdate();
        }
        return;
      }
      if (mappedInput.wasItemTapped(touchedMenuIndex) && touchedMenuIndex >= 0 && touchedMenuIndex < menuCount) {
        minimalMenuIndex = touchedMenuIndex;
        activateMinimalMenuAction();
        return;
      }

      int touchX = 0;
      int touchY = 0;
      if (mappedInput.wasScreenTouchDown(touchX, touchY) &&
          !containsPoint(MinimalTheme::buttonMenuPanelRect(renderer, menuCount), touchX, touchY)) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }

      buttonNavigator.onPreviousPress([this, menuCount] {
        minimalMenuIndex = ButtonNavigator::previousIndex(minimalMenuIndex, menuCount);
        requestUpdate();
      });
      buttonNavigator.onNextPress([this, menuCount] {
        minimalMenuIndex = ButtonNavigator::nextIndex(minimalMenuIndex, menuCount);
        requestUpdate();
      });
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        activateMinimalMenuAction();
      }
      return;
    }

    switch (mappedInput.wasSwipe()) {
      case MappedInputManager::SwipeDir::Down:
        minimalHomeNavIndex = 2;
        onSettingsOpen();
        return;
      case MappedInputManager::SwipeDir::Right:
        minimalHomeNavIndex = 1;
        onFileBrowserOpen();
        return;
      case MappedInputManager::SwipeDir::Up:
        minimalHomeNavIndex = 0;
        minimalMenuOpen = true;
        minimalMenuIndex = 0;
        requestUpdate();
        return;
      case MappedInputManager::SwipeDir::Left:
        if (mappedInput.hasTouch() && canSwapHomeBook()) {
          showNextRecentBookOnHome();
          return;
        }
        break;
      case MappedInputManager::SwipeDir::None:
        break;
    }

    if (canSwapHomeBook() && mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK) &&
        mappedInput.getHeldTime() >= HOME_BOOK_SWAP_LONG_PRESS_MS) {
      homeBookSwapLongPressHandled = true;
      showNextRecentBookOnHome();
      return;
    }

    const int homeNavCount = minimalHomeNavCount(!recentBooks.empty());
    if (minimalHomeNavIndex >= homeNavCount) {
      minimalHomeNavIndex = homeNavCount - 1;
    }

    // Touch readers do not show the front-button hints, so retain their
    // existing side-button handling without moving the non-touch hint focus.
    if (mappedInput.hasTouch()) {
      if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
        minimalHomeNavIndex = minimalHomeNavIndex < 0
                                  ? homeNavCount - 1
                                  : ButtonNavigator::previousIndex(minimalHomeNavIndex, homeNavCount);
        requestUpdate();
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
        minimalHomeNavIndex =
            minimalHomeNavIndex < 0 ? 0 : ButtonNavigator::nextIndex(minimalHomeNavIndex, homeNavCount);
        requestUpdate();
        return;
      }
    }

    auto activateMinimalHomeNav = [this](int index) {
      switch (index) {
        case 0:
          minimalMenuOpen = true;
          minimalMenuIndex = 0;
          requestUpdate();
          break;
        case 1:
          onFileBrowserOpen();
          break;
        case 2:
          onSettingsOpen();
          break;
        case 3:
          onContinueReading();
          break;
      }
    };

    int touchedHomeNav = -1;
    if (mappedInput.wasItemTouchedDown(touchedHomeNav) && touchedHomeNav >= 0 && touchedHomeNav < homeNavCount) {
      if (minimalHomeNavIndex != touchedHomeNav) {
        minimalHomeNavIndex = touchedHomeNav;
        requestUpdate();
      }
      return;
    }
    int touchedBookIndex = -1;
    if (mappedInput.wasCoverTouchedDown(touchedBookIndex) && touchedBookIndex >= 0 && !recentBooks.empty()) {
      if (minimalHomeNavIndex != 3) {
        minimalHomeNavIndex = 3;
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasItemTapped(touchedHomeNav) && touchedHomeNav >= 0 && touchedHomeNav < homeNavCount) {
      minimalHomeNavIndex = touchedHomeNav;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (mappedInput.wasCoverTapped(touchedBookIndex) && touchedBookIndex >= 0 && !recentBooks.empty()) {
      minimalHomeNavIndex = 3;
      onContinueReading();
      return;
    }

    if (releasedFrontButton == HalGPIO::BTN_BACK) {
      minimalHomeNavIndex = 0;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_CONFIRM) {
      minimalHomeNavIndex = 1;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_LEFT) {
      minimalHomeNavIndex = 2;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_RIGHT) {
      if (!recentBooks.empty()) {
        minimalHomeNavIndex = 3;
        activateMinimalHomeNav(minimalHomeNavIndex);
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      onContinueReading();
      return;
    }
    return;
  }

  const bool isCarousel =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const bool carouselTouchOnly = isCarousel && mappedInput.hasTouchHardware();
  const int previousHighlightedBookIdx = getHighlightedBookIndex();
  const int visibleBookCount = getVisibleRecentBookCount();
  const int carouselMenuItemCount =
      isCarousel
          ? static_cast<int>(buildHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings).size())
          : 0;

  MappedInputManager::SwipeDir carouselSwipe = MappedInputManager::SwipeDir::None;
  int carouselSwipeStartX = 0;
  int carouselSwipeStartY = 0;
  int carouselSwipeEndX = 0;
  int carouselSwipeEndY = 0;
  const bool hasCarouselSwipe =
      carouselTouchOnly && mappedInput.wasSwipeWithPoints(carouselSwipe, carouselSwipeStartX, carouselSwipeStartY,
                                                          carouselSwipeEndX, carouselSwipeEndY);
  const bool carouselSwipeStartsInMenu =
      hasCarouselSwipe && containsPoint(LyraCarouselTheme::buttonMenuTouchRect(renderer, carouselMenuItemCount),
                                        carouselSwipeStartX, carouselSwipeStartY);
  if (hasCarouselSwipe && carouselMenuTouchDownIndex >= 0) {
    carouselMenuTouchDownIndex = -1;
    requestUpdate();
  }

  // A touch swipe can also satisfy the generic Back gesture. Keep it in the
  // carousel path so a left-edge swipe cannot open the selected book instead.
  if (!hasCarouselSwipe && mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    backPressSeen = true;
  }

  // Minimal and Dashboard already returned through their dedicated home
  // interaction path above. On other themes, Front 1 ("Read") opens the
  // currently highlighted book when focused on a book!
  if (!carouselTouchOnly && !hasCarouselSwipe && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      backPressSeen && !recentBooks.empty()) {
    const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
    const bool isSplit = isPersistentSplitMenuTheme(activeTheme);
    const auto& metrics = UITheme::getInstance().getMetrics();
    const bool focusedOnBook =
        (isSplit && splitTopBookFocused) ||
        (!isSplit && !metrics.homeContinueReadingInMenu && selectorIndex >= 0 &&
         selectorIndex < visibleBookCount);
    if (focusedOnBook) {
      const int idx = std::clamp(getHighlightedBookIndex(), 0, static_cast<int>(recentBooks.size()) - 1);
      onSelectBook(recentBooks[idx].path);
    }
    return;
  }

  auto activateHomeMenuAction = [this](const HomeMenuAction action) {
    switch (action) {
      case HomeMenuAction::BrowseFiles:
        onFileBrowserOpen();
        break;
      case HomeMenuAction::ContinueReading:
        onContinueReading();
        break;
      case HomeMenuAction::RecentBooks:
        onRecentsOpen();
        break;
      case HomeMenuAction::OpdsBrowser:
        onOpdsBrowserOpen();
        break;
      case HomeMenuAction::ReadingStats:
        onReadingStatsOpen();
        break;
      case HomeMenuAction::Bookmarks:
        onSavedItemsOpen();
        break;
      case HomeMenuAction::FileTransfer:
        onFileTransferOpen();
        break;
      case HomeMenuAction::Settings:
        onSettingsOpen();
        break;
    }
  };

  auto activateSelectedHomeItem = [this, visibleBookCount, &activateHomeMenuAction]() {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
    if ((isPersistentSplitMenuTheme(activeTheme) || activeTheme == CrossPointSettings::UI_THEME::IPOD) &&
        splitTopBookFocused && visibleBookCount > 0) {
      const int bookIdx = std::clamp(lastCarouselBookIndex, 0, visibleBookCount - 1);
      onSelectBook(recentBooks[bookIdx].path);
      return;
    }
    if (!metrics.homeContinueReadingInMenu && selectorIndex < visibleBookCount) {
      onSelectBook(recentBooks[selectorIndex].path);
      return;
    }

    auto menuItems = buildSelectableHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings,
                                                  metrics.homeContinueReadingInMenu && !recentBooks.empty());
    const int menuSelectedIndex = selectorIndex - getHomeMenuSelectionOffset(recentBooks);
    if (menuSelectedIndex < 0 || menuSelectedIndex >= static_cast<int>(menuItems.size())) {
      return;
    }

    activateHomeMenuAction(menuItems[menuSelectedIndex].action);
  };

  if (homeBookSwapLongPressHandled) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      homeBookSwapLongPressHandled = false;
    }
    return;
  }

  if (!isCarousel && canSwapHomeBook() && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() >= HOME_BOOK_SWAP_LONG_PRESS_MS) {
    homeBookSwapLongPressHandled = true;
    showNextRecentBookOnHome();
    return;
  }

  if (static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA &&
      mappedInput.hasTouch() && canSwapHomeBook() && mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Left) {
    showNextRecentBookOnHome();
    return;
  }

  if (isCarousel) {
    const int bookCount = visibleBookCount;
    const int menuItemCount = carouselMenuItemCount;
    bool inCarouselRow = (selectorIndex < bookCount);
    const int menuIdx = inCarouselRow ? 0 : (selectorIndex - bookCount);

    auto handleTouch = [&](const bool activate) {
      int touchedMenuIndex = -1;
      if (!activate && mappedInput.wasItemTouchedDown(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= menuItemCount) return false;
        carouselMenuTouchDownIndex = touchedMenuIndex;
        requestUpdate();
        return true;
      }
      if (activate && mappedInput.wasItemTapped(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= menuItemCount) return false;
        carouselMenuTouchDownIndex = -1;
        const auto menuItems = buildHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
        activateHomeMenuAction(menuItems[touchedMenuIndex].action);
        return true;
      }

      int bookIndex = -1;
      if (bookCount > 0 &&
          (activate ? mappedInput.wasCoverTapped(bookIndex) : mappedInput.wasCoverTouchedDown(bookIndex))) {
        bookIndex = std::clamp(bookIndex, 0, bookCount - 1);
        const int previousSelectorIndex = selectorIndex;
        const bool wasSelectedAtTouchStart = !activate && inCarouselRow && previousSelectorIndex == bookIndex;
        const bool shouldActivateBook =
            activate && ((carouselCoverTouchDownIndex == bookIndex && carouselCoverTouchDownWasSelected) ||
                         (carouselCoverTouchDownIndex < 0 && inCarouselRow && previousSelectorIndex == bookIndex));
        selectorIndex = bookIndex;
        lastCarouselBookIndex = bookIndex;
        if (!activate) {
          carouselCoverTouchDownIndex = bookIndex;
          carouselCoverTouchDownWasSelected = wasSelectedAtTouchStart;
        } else {
          carouselCoverTouchDownIndex = -1;
          carouselCoverTouchDownWasSelected = false;
        }
        if (selectorIndex != previousSelectorIndex) {
          invalidateCoverCache();
          // Touch-down returns early so the selected cover can repaint before
          // the finger lifts; keep the stats/context used by the next action
          // in sync with that new selection.
          updateHighlightedBookContext(false);
        }
        if (shouldActivateBook) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }
      return false;
    };

    if (!hasCarouselSwipe && handleTouch(/*activate=*/false)) {
      return;
    }
    if (!hasCarouselSwipe && handleTouch(/*activate=*/true)) {
      return;
    }
    // A release outside the icon strip (including a cancelled tap) must clear
    // the transient touch highlight without changing carousel selection.
    if (!hasCarouselSwipe && carouselMenuTouchDownIndex >= 0 && mappedInput.wasScreenTouchReleased()) {
      carouselMenuTouchDownIndex = -1;
      requestUpdate();
      return;
    }

    auto moveRight = [&]() {
      if (inCarouselRow && bookCount > 0) {
        selectorIndex = (selectorIndex + 1) % bookCount;
        lastCarouselBookIndex = selectorIndex;
      } else if (!inCarouselRow) {
        const int nextMenu = (menuIdx + 1) % menuItemCount;
        lastHomeMenuIndex = nextMenu;
        selectorIndex = bookCount + nextMenu;
      }
      requestUpdate();
    };
    auto moveLeft = [&]() {
      if (inCarouselRow && bookCount > 0) {
        selectorIndex = (selectorIndex + bookCount - 1) % bookCount;
        lastCarouselBookIndex = selectorIndex;
      } else if (!inCarouselRow) {
        const int nextMenu = (menuIdx + menuItemCount - 1) % menuItemCount;
        lastHomeMenuIndex = nextMenu;
        selectorIndex = bookCount + nextMenu;
      }
      requestUpdate();
    };

    bool handledHorizontalNav = false;
    if (hasCarouselSwipe) {
      // A swipe that starts in the icon strip is consumed. It must not select
      // an icon or turn into carousel navigation as it passes through one.
      if (carouselSwipeStartsInMenu) return;

      switch (carouselSwipe) {
        case MappedInputManager::SwipeDir::Left:
        case MappedInputManager::SwipeDir::Right:
          if (bookCount <= 0) return;
          if (!inCarouselRow) {
            selectorIndex = std::clamp(lastCarouselBookIndex, 0, bookCount - 1);
            lastCarouselBookIndex = selectorIndex;
            inCarouselRow = true;
            invalidateCoverCache();
          }
          if (carouselSwipe == MappedInputManager::SwipeDir::Left) {
            moveRight();
          } else {
            moveLeft();
          }
          handledHorizontalNav = true;
          break;
        case MappedInputManager::SwipeDir::None:
        case MappedInputManager::SwipeDir::Up:
        case MappedInputManager::SwipeDir::Down:
          break;
      }
    }

    if (!carouselTouchOnly) {
      // Smart dual-partition controls for Lyra Carousel:
      // Edge Side Up/Down flips books above AND directs OK to open that book (keeping bottom highlight visible);
      // Front Left/Right moves bottom icons AND directs OK to open that icon!
      if (mappedInput.wasPressed(MappedInputManager::Button::Down) && bookCount > 0) {
        lastCarouselBookIndex = (std::clamp(lastCarouselBookIndex, 0, bookCount - 1) + 1) % bookCount;
        splitTopBookFocused = true;
        if (menuItemCount > 0) {
          lastHomeMenuIndex = std::clamp(lastHomeMenuIndex, 0, menuItemCount - 1);
          selectorIndex = bookCount + lastHomeMenuIndex;
        }
        requestUpdate();
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Up) && bookCount > 0) {
        lastCarouselBookIndex = (std::clamp(lastCarouselBookIndex, 0, bookCount - 1) + bookCount - 1) % bookCount;
        splitTopBookFocused = true;
        if (menuItemCount > 0) {
          lastHomeMenuIndex = std::clamp(lastHomeMenuIndex, 0, menuItemCount - 1);
          selectorIndex = bookCount + lastHomeMenuIndex;
        }
        requestUpdate();
      }
      if (!handledHorizontalNav && mappedInput.wasPressed(MappedInputManager::Button::Right) && menuItemCount > 0) {
        const int nextMenu = (std::clamp(lastHomeMenuIndex, 0, menuItemCount - 1) + 1) % menuItemCount;
        lastHomeMenuIndex = nextMenu;
        splitTopBookFocused = false;
        selectorIndex = bookCount + nextMenu;
        requestUpdate();
      }
      if (!handledHorizontalNav && mappedInput.wasPressed(MappedInputManager::Button::Left) && menuItemCount > 0) {
        const int nextMenu = (std::clamp(lastHomeMenuIndex, 0, menuItemCount - 1) + menuItemCount - 1) % menuItemCount;
        lastHomeMenuIndex = nextMenu;
        splitTopBookFocused = false;
        selectorIndex = bookCount + nextMenu;
        requestUpdate();
      }
    }
  } else {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const auto menuItems = buildSelectableHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings,
                                                        metrics.homeContinueReadingInMenu && !recentBooks.empty());
    auto handleTouch = [&](const bool activate) {
      int touchedBookIndex = -1;
      if (activate ? mappedInput.wasCoverTapped(touchedBookIndex) : mappedInput.wasCoverTouchedDown(touchedBookIndex)) {
        if (touchedBookIndex < 0 || touchedBookIndex >= visibleBookCount) return false;
        const int previousSelectorIndex = selectorIndex;
        selectorIndex = metrics.homeContinueReadingInMenu ? 0 : touchedBookIndex;
        if (activate) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }

      int touchedMenuIndex = -1;
      if (activate ? mappedInput.wasItemTapped(touchedMenuIndex) : mappedInput.wasItemTouchedDown(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= static_cast<int>(menuItems.size())) return false;
        const int previousSelectorIndex = selectorIndex;
        selectorIndex = getHomeMenuSelectionOffset(recentBooks) + touchedMenuIndex;
        if (activate) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }
      return false;
    };

    if (handleTouch(/*activate=*/false)) {
      return;
    }
    if (handleTouch(/*activate=*/true)) {
      return;
    }

    const int menuCount = getMenuItemCount();
    const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
    const int shelfCount = getVisibleRecentBookCount();
    const int menuOffset = getHomeMenuSelectionOffset(recentBooks);
    const int bottomMenuCount = std::max(0, menuCount - menuOffset);

    if (activeTheme == CrossPointSettings::UI_THEME::IPOD && bottomMenuCount > 0) {
      // Side buttons change the active book; front Left/Right moves the menu.
      // Confirm opens whichever side was most recently navigated.
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (splitTopBookFocused && shelfCount > 0) {
          const int bookIndex = std::clamp(lastCarouselBookIndex, 0, shelfCount - 1);
          onSelectBook(recentBooks[bookIndex].path);
          return;
        }
        const int cur = std::clamp(lastHomeMenuIndex, 0, bottomMenuCount - 1);
        selectorIndex = menuOffset + cur;
        activateSelectedHomeItem();
        return;
      }
      buttonNavigator.onPressAndContinuous(
          {MappedInputManager::Button::Down, MappedInputManager::Button::Down}, [this, shelfCount] {
            if (shelfCount <= 0) return;
            const int cur = std::clamp(lastCarouselBookIndex, 0, shelfCount - 1);
            lastCarouselBookIndex = ButtonNavigator::nextIndex(cur, shelfCount);
            splitTopBookFocused = true;
            updateHighlightedBookContext();
            requestUpdate();
          });
      buttonNavigator.onPressAndContinuous(
          {MappedInputManager::Button::Up, MappedInputManager::Button::Up}, [this, shelfCount] {
            if (shelfCount <= 0) return;
            const int cur = std::clamp(lastCarouselBookIndex, 0, shelfCount - 1);
            lastCarouselBookIndex = ButtonNavigator::previousIndex(cur, shelfCount);
            splitTopBookFocused = true;
            updateHighlightedBookContext();
            requestUpdate();
          });
      buttonNavigator.onPressAndContinuous(
          {MappedInputManager::Button::Right, MappedInputManager::Button::Right},
          [this, menuOffset, bottomMenuCount] {
            lastHomeMenuIndex =
                ButtonNavigator::nextIndex(std::clamp(lastHomeMenuIndex, 0, bottomMenuCount - 1), bottomMenuCount);
            splitTopBookFocused = false;
            selectorIndex = menuOffset + lastHomeMenuIndex;
            requestUpdate();
          });
      buttonNavigator.onPressAndContinuous(
          {MappedInputManager::Button::Left, MappedInputManager::Button::Left},
          [this, menuOffset, bottomMenuCount] {
            lastHomeMenuIndex = ButtonNavigator::previousIndex(
                std::clamp(lastHomeMenuIndex, 0, bottomMenuCount - 1), bottomMenuCount);
            splitTopBookFocused = false;
            selectorIndex = menuOffset + lastHomeMenuIndex;
            requestUpdate();
          });
      return;
    }

    struct HomeStepAction {
      HomeActivity* self;
      int8_t dir;  // 0=Down, 1=Up, 2=Right, 3=Left
      int menuCount;
      int menuOffset;
      int shelfCount;
      int bottomMenuCount;
      CrossPointSettings::UI_THEME theme;

      void operator()() const {
        int& idx = self->selectorIndex;
        if (theme == CrossPointSettings::UI_THEME::ZEN && bottomMenuCount > 0) {
          // Spidey 2D D-pad: Side Up/Down moves vertically (Hero <-> 2-col tiles, preserving menu spot);
          // Front Left/Right steps smoothly across Hero and tiles.
          if (dir == 0) {
            if (idx < menuOffset) {
              idx = menuOffset + std::clamp(self->lastHomeMenuIndex, 0, bottomMenuCount - 1);
            } else {
              const int tileIdx = idx - menuOffset;
              if (tileIdx + 2 < bottomMenuCount) {
                idx += 2;
              } else if ((bottomMenuCount & 1) == 1 && tileIdx == bottomMenuCount - 2) {
                idx = menuCount - 1;
              } else {
                self->lastHomeMenuIndex = tileIdx;
                idx = 0;
              }
            }
          } else if (dir == 1) {
            if (idx < menuOffset) {
              idx = menuOffset + std::clamp(self->lastHomeMenuIndex, 0, bottomMenuCount - 1);
            } else {
              const int tileIdx = idx - menuOffset;
              if (tileIdx >= 2) {
                idx -= 2;
              } else if (menuOffset > 0) {
                self->lastHomeMenuIndex = tileIdx;
                idx = 0;
              } else {
                idx = menuCount - 1;
              }
            }
          } else if (dir == 2) {
            idx = ButtonNavigator::nextIndex(idx, menuCount);
          } else {
            idx = ButtonNavigator::previousIndex(idx, menuCount);
          }
          if (idx >= menuOffset) {
            self->lastHomeMenuIndex = idx - menuOffset;
          }
        } else if (isPersistentSplitMenuTheme(theme) && bottomMenuCount > 0) {
          // Smart dual-partition controls:
          // Edge Side Up/Down flips books above AND directs OK to open that book (keeping bottom menu highlighted!);
          // Front Left/Right moves bottom menu highlight AND directs OK to open that menu item!
          if (dir == 0) {
            if (shelfCount > 0) {
              const int baseIdx = std::clamp(self->lastCarouselBookIndex, 0, shelfCount - 1);
              self->lastCarouselBookIndex = ButtonNavigator::nextIndex(baseIdx, shelfCount);
              self->splitTopBookFocused = true;
            }
            self->lastHomeMenuIndex = std::clamp(self->lastHomeMenuIndex, 0, bottomMenuCount - 1);
            idx = menuOffset + self->lastHomeMenuIndex;
          } else if (dir == 1) {
            if (shelfCount > 0) {
              const int baseIdx = std::clamp(self->lastCarouselBookIndex, 0, shelfCount - 1);
              self->lastCarouselBookIndex = ButtonNavigator::previousIndex(baseIdx, shelfCount);
              self->splitTopBookFocused = true;
            }
            self->lastHomeMenuIndex = std::clamp(self->lastHomeMenuIndex, 0, bottomMenuCount - 1);
            idx = menuOffset + self->lastHomeMenuIndex;
          } else {
            const int cur = std::clamp(self->lastHomeMenuIndex, 0, bottomMenuCount - 1);
            const int nextCur = (dir == 2) ? ButtonNavigator::nextIndex(cur, bottomMenuCount)
                                           : ButtonNavigator::previousIndex(cur, bottomMenuCount);
            self->lastHomeMenuIndex = nextCur;
            self->splitTopBookFocused = false;
            idx = menuOffset + nextCur;
          }
        } else {
          idx = (dir == 0 || dir == 2) ? ButtonNavigator::nextIndex(idx, menuCount)
                                       : ButtonNavigator::previousIndex(idx, menuCount);
          if (idx >= menuOffset && bottomMenuCount > 0) {
            self->lastHomeMenuIndex = std::clamp(idx - menuOffset, 0, bottomMenuCount - 1);
          }
        }
        self->requestUpdate();
      }
    };

    buttonNavigator.onPressAndContinuous(
        {MappedInputManager::Button::Down, MappedInputManager::Button::Down},
        HomeStepAction{this, 0, menuCount, menuOffset, shelfCount, bottomMenuCount, activeTheme});
    buttonNavigator.onPressAndContinuous(
        {MappedInputManager::Button::Up, MappedInputManager::Button::Up},
        HomeStepAction{this, 1, menuCount, menuOffset, shelfCount, bottomMenuCount, activeTheme});
    buttonNavigator.onPressAndContinuous(
        {MappedInputManager::Button::Right, MappedInputManager::Button::Right},
        HomeStepAction{this, 2, menuCount, menuOffset, shelfCount, bottomMenuCount, activeTheme});
    buttonNavigator.onPressAndContinuous(
        {MappedInputManager::Button::Left, MappedInputManager::Button::Left},
        HomeStepAction{this, 3, menuCount, menuOffset, shelfCount, bottomMenuCount, activeTheme});
  }

  if (getHighlightedBookIndex() != previousHighlightedBookIdx) {
    updateHighlightedBookContext();
    if (isSingleCardMultiBookTheme(static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme))) {
      invalidateCoverCache();
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && !(isCarousel && mappedInput.hasTouchHardware())) {
    // True On/Off switch button behavior: when ONLY "Read" is shown (focused on a book),
    // the hidden Front 2 ("Select") button MUST NOT trigger any action!
    const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
    const auto& metrics = UITheme::getInstance().getMetrics();
    const bool isSplit = isPersistentSplitMenuTheme(activeTheme);
    const bool focusedOnBook =
        !recentBooks.empty() &&
        ((isSplit && splitTopBookFocused) ||
         (!isSplit && !metrics.homeContinueReadingInMenu && selectorIndex >= 0 && selectorIndex < visibleBookCount));
    if (!focusedOnBook) {
      activateSelectedHomeItem();
    }
  }
}

bool HomeActivity::handleShortcutAction(const CrossPointSettings::SHORT_PWRBTN action) {
  if (action == CrossPointSettings::SHORT_PWRBTN::FILE_BROWSER) {
    onFileBrowserOpen();
    return true;
  }

  if (action != CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS) {
    return false;
  }

  if (quickActionsLongPowerHandled && mappedInput.wasReleased(MappedInputManager::Button::Power)) {
    quickActionsLongPowerHandled = false;
    return true;
  }

  QuickActions::showConfiguredPopup(
      quickActionsPopup, [this] { requestUpdate(); },
      [this](const auto selectedAction) {
        if (selectedAction == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH) {
          // OptionPopup has already dismissed itself. Repaint Home before flushing
          // so the full refresh cannot preserve the popup in the panel image.
          initialRefreshMode = HalDisplay::FULL_REFRESH;
          requestUpdate();
          return;
        }
        dispatchShortcutAction(selectedAction);
      },
      [](const auto selectedAction) {
        return isPowerButtonActionAvailableOutsideReader(selectedAction) ||
               selectedAction == CrossPointSettings::SHORT_PWRBTN::FILE_BROWSER;
      });
  return true;
}

void HomeActivity::render(RenderLock&&) {
  if (quickActionsPopup.processRender(renderer, mappedInput)) {
    return;
  }

  invalidatePolarityMismatchedCaches();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto displayHomeBuffer = [this] {
    renderer.displayBuffer(initialRefreshMode);
    initialRefreshMode = HalDisplay::FAST_REFRESH;
  };

  if (showingThemeNavGuide) {
    renderer.clearScreen();
    const char* tName = "";
    const char* tDesc = "";
    const char* tSide = "";
    const char* tFront = "";
    getThemeGuideInfo(SETTINGS.uiTheme, tName, tDesc, tSide, tFront);

    const int padX = 28;
    const int cardW = pageWidth - padX * 2;
    const int cardH = 508;
    const int cardX = padX;
    const int cardY = (pageHeight - metrics.buttonHintsHeight - cardH) / 2;

    renderer.fillRoundedRect(cardX, cardY, cardW, 64, 16, true, true, false, false, Color::LightGray);
    renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, 16, true);
    renderer.drawLine(cardX + 2, cardY + 64, cardX + cardW - 2, cardY + 64, 2, true);

    char hdrBuf[64];
    snprintf(hdrBuf, sizeof(hdrBuf), "%s Navigation", tName);
    const std::string hdrVis = renderer.truncatedText(BITTER_16_FONT_ID, hdrBuf, cardW - 28, EpdFontFamily::BOLD);
    const int hw = renderer.getTextWidth(BITTER_16_FONT_ID, hdrVis.c_str(), EpdFontFamily::BOLD);
    const int headLH = renderer.getLineHeight(BITTER_16_FONT_ID);
    renderer.drawText(BITTER_16_FONT_ID, cardX + (cardW - hw) / 2, cardY + (64 - headLH) / 2, hdrVis.c_str(), true,
                      EpdFontFamily::BOLD);

    const int bx = cardX + 24;
    const int bw = cardW - 48;
    const int subLH = renderer.getLineHeight(UI_10_FONT_ID);
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int pillY = cardY + cardH - 58;
    int y = cardY + 80;

    const auto dLines = renderer.wrappedText(UI_10_FONT_ID, tDesc, bw, 2);
    for (const auto& l : dLines) {
      renderer.drawText(UI_10_FONT_ID, bx, y, l.c_str(), true);
      y += subLH + 2;
    }
    y += 10;
    renderer.drawLine(bx, y, bx + bw, y, true);
    y += 14;

    const char* rowTitles[3] = {"Side Buttons (Edge)", "Adaptive Buttons (Read / Select)", "Why Buttons Switch"};
    const char* rowBodies[3] = {
        tSide, tFront, "Only active buttons light up per UI & focus - zero clutter, faster one-hand control."};
    for (int i = 0; i < 3; ++i) {
      if (y + subLH > pillY - 18) break;
      renderer.fillRoundedRect(bx, y + 4, 8, 8, 4, Color::Black);
      renderer.drawText(UI_10_FONT_ID, bx + 16, y, rowTitles[i], true, EpdFontFamily::BOLD);
      y += subLH + 3;
      const auto rLines = renderer.wrappedText(SMALL_FONT_ID, rowBodies[i], bw - 16, 2);
      for (const auto& l : rLines) {
        if (y + smallLH > pillY - 14) break;
        renderer.drawText(SMALL_FONT_ID, bx + 16, y, l.c_str(), true);
        y += smallLH + 2;
      }
      y += 12;
    }
    const int pillGap = 12;
    const int leftPillW = (bw - pillGap) / 2;
    const int rightPillW = bw - leftPillW - pillGap;
    const int rightPillX = bx + leftPillW + pillGap;

    // Left action pill: "Don't show again" (Front 1 / Back)
    renderer.drawRoundedRect(bx, pillY, leftPillW, 38, 1, 10, true);
    const std::string offTxt = renderer.truncatedText(UI_10_FONT_ID, "Don't show again", leftPillW - 12);
    const int offW = renderer.getTextWidth(UI_10_FONT_ID, offTxt.c_str());
    renderer.drawText(UI_10_FONT_ID, bx + (leftPillW - offW) / 2, pillY + (38 - subLH) / 2, offTxt.c_str(), true);

    // Right action pill: "Got it" (Front 2 / OK)
    renderer.fillRoundedRect(rightPillX, pillY, rightPillW, 38, 10, Color::LightGray);
    renderer.drawRoundedRect(rightPillX, pillY, rightPillW, 38, 2, 10, true);
    const char* okTxt = "Got it";
    const int okW = renderer.getTextWidth(UI_10_FONT_ID, okTxt, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, rightPillX + (rightPillW - okW) / 2, pillY + (38 - subLH) / 2, okTxt, true,
                      EpdFontFamily::BOLD);

    const auto labels = mappedInput.mapLabels("Don't show", "Got it", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  if (welcomeStep > 0) {
    renderer.clearScreen();
    const int padX = 24;
    const int cardX = padX;
    const int cardW = pageWidth - padX * 2;
    const int cardY = 24;
    const int cardH = pageHeight - cardY - metrics.buttonHintsHeight - 18;
    renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, 16, true);
    renderer.drawRoundedRect(cardX + 4, cardY + 4, cardW - 8, cardH - 8, 1, 13, true);

    // Top onboarding step progress dots (6 steps, new-phone unboxing style)
    constexpr int kTotalSteps = 6;
    const int dotStep = 24;
    const int dotsW = (kTotalSteps - 1) * dotStep;
    const int dotsStartX = cardX + (cardW - dotsW) / 2;
    const int dotsY = cardY + 28;
    for (int s = 1; s <= kTotalSteps; ++s) {
      const int dx = dotsStartX + (s - 1) * dotStep;
      BaseTheme::drawPokeball(renderer, dx, dotsY, s == welcomeStep ? 7 : 5, s <= welcomeStep);
    }

    static constexpr const char* kFontNames[CrossPointSettings::FONT_FAMILY_COUNT] = {"Lexend Deca", "Bitter"};
    static constexpr const char* kSizeNames[CrossPointSettings::FONT_SIZE_COUNT] = {"Tiny", "Small", "Medium", "Large"};
    const char* curThemeName = "";
    const char* curThemeDesc = "";
    const char* curThemeSide = "";
    const char* curThemeFront = "";
    getThemeGuideInfo(SETTINGS.uiTheme, curThemeName, curThemeDesc, curThemeSide, curThemeFront);
    const char* curFontName =
        SETTINGS.sdFontFamilyName[0] != '\0'
            ? SETTINGS.sdFontFamilyName
            : kFontNames[SETTINGS.fontFamily < CrossPointSettings::FONT_FAMILY_COUNT ? SETTINGS.fontFamily : 0];
    const auto effSize = SETTINGS.getEffectiveReaderFontSize();
    const char* curSizeName = kSizeNames[effSize < CrossPointSettings::FONT_SIZE_COUNT ? effSize : 1];
    const char* curOwner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "Wunna";

    const int headY = dotsY + 24;
    const int headLH = renderer.getLineHeight(BITTER_16_FONT_ID);
    const int subLH = renderer.getLineHeight(UI_10_FONT_ID);
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    auto drawStepHeader = [&](const char* headline, const char* subtitle) -> int {
      const int hw = renderer.getTextWidth(BITTER_16_FONT_ID, headline, EpdFontFamily::BOLD);
      renderer.drawText(BITTER_16_FONT_ID, cardX + (cardW - hw) / 2, headY, headline, true, EpdFontFamily::BOLD);
      const int sw = renderer.getTextWidth(UI_10_FONT_ID, subtitle);
      renderer.drawText(UI_10_FONT_ID, cardX + (cardW - sw) / 2, headY + headLH + 6, subtitle, true);
      const int ruleY = headY + headLH + subLH + 22;
      renderer.drawLine(cardX + 24, ruleY, cardX + cardW - 24, ruleY, true);
      return ruleY + 20;
    };

    const int bodyX = cardX + 24;
    const int bodyW = cardW - 48;
    const int trackY = cardY + cardH - 22;
    const int bodyBottomY = trackY - 46;
    const char* btn2 = "Next";
    const char* btn3 = "";
    const char* btn4 = "";

    if (welcomeStep == 1) {
      int y = drawStepHeader("Hello!", tr(STR_READER_SETUP));
      static constexpr const char* kIntroTitles[4] = {
          "12 Themes, Sleep & Power Off Art",
          "Adaptive Read / Select Buttons",
          "How to Use Dictionary",
          "Public Library & Quick Setup",
      };
      static constexpr const char* kIntroBodies[4] = {
          "TCG Card, Spidey, Bookshelf, Accordion Album, Live iPod & Mario.",
          "Buttons switch on/off by UI & screen for cleaner, faster one-hand control.",
          "While reading: open Menu -> Dictionary or hold OK on a word.",
          "Verified free libraries + custom Sleep & Power Off photos. Let's set up!",
      };
      for (int i = 0; i < 4; ++i) {
        if (y + subLH + smallLH * 2 > bodyBottomY) break;
        BaseTheme::drawPokeball(renderer, bodyX + 6, y + subLH / 2, 5, (i & 1) == 0);
        renderer.drawText(UI_10_FONT_ID, bodyX + 20, y, kIntroTitles[i], true, EpdFontFamily::BOLD);
        y += subLH + 3;
        const auto lines = renderer.wrappedText(SMALL_FONT_ID, kIntroBodies[i], bodyW - 20, 2);
        for (const auto& l : lines) {
          renderer.drawText(SMALL_FONT_ID, bodyX + 20, y, l.c_str(), true);
          y += smallLH;
        }
        y += 14;
      }
      btn2 = "Start";
      btn4 = "Next";
    } else if (welcomeStep == 2) {
      const int y = drawStepHeader("What's your name?", "Shown in your status bar & calendar");
      const int boxH = 128;
      const int boxY = y + std::max(12, (bodyBottomY - y - boxH) / 2);
      renderer.drawRoundedRect(bodyX, boxY, bodyW, boxH, 2, 14, true);
      const std::string nameVis =
          renderer.truncatedText(BITTER_16_FONT_ID, curOwner, bodyW - 32, EpdFontFamily::BOLD);
      const int nw = renderer.getTextWidth(BITTER_16_FONT_ID, nameVis.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(BITTER_16_FONT_ID, bodyX + (bodyW - nw) / 2, boxY + 30, nameVis.c_str(), true,
                        EpdFontFamily::BOLD);
      const char* tip = "Press Edit to type your nickname, or Next to keep it";
      const auto tipLines = renderer.wrappedText(SMALL_FONT_ID, tip, bodyW - 28, 2);
      int ty = boxY + 30 + headLH + 16;
      for (const auto& l : tipLines) {
        const int lw = renderer.getTextWidth(SMALL_FONT_ID, l.c_str());
        renderer.drawText(SMALL_FONT_ID, bodyX + (bodyW - lw) / 2, ty, l.c_str(), true);
        ty += smallLH;
      }
      btn2 = "Edit";
      btn4 = "Next";
    } else if (welcomeStep == 3) {
      const int y = drawStepHeader("Pick your theme", "Use < > or side buttons to explore all 12");
      const int boxH = 264;
      const int boxY = y + std::max(8, (bodyBottomY - y - boxH) / 2);
      renderer.fillRoundedRect(bodyX, boxY, bodyW, 42, 12, true, true, false, false, Color::LightGray);
      renderer.drawRoundedRect(bodyX, boxY, bodyW, boxH, 2, 12, true);
      renderer.drawLine(bodyX + 2, boxY + 42, bodyX + bodyW - 2, boxY + 42, 2, true);
      char idxBuf[24];
      const unsigned dispIdx = (SETTINGS.uiTheme > CrossPointSettings::UI_THEME::LYRA_3_COVERS)
                                   ? static_cast<unsigned>(SETTINGS.uiTheme)
                                   : static_cast<unsigned>(SETTINGS.uiTheme) + 1u;
      snprintf(idxBuf, sizeof(idxBuf), "<   %u / 12   >", dispIdx);
      const int iw = renderer.getTextWidth(UI_10_FONT_ID, idxBuf, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, bodyX + (bodyW - iw) / 2, boxY + (42 - subLH) / 2, idxBuf, true,
                        EpdFontFamily::BOLD);

      const int tnw = renderer.getTextWidth(BITTER_16_FONT_ID, curThemeName, EpdFontFamily::BOLD);
      renderer.drawText(BITTER_16_FONT_ID, bodyX + (bodyW - tnw) / 2, boxY + 56, curThemeName, true,
                        EpdFontFamily::BOLD);
      const auto descLines = renderer.wrappedText(UI_10_FONT_ID, curThemeDesc, bodyW - 32, 2);
      int dy = boxY + 56 + headLH + 10;
      for (const auto& l : descLines) {
        const int lw = renderer.getTextWidth(UI_10_FONT_ID, l.c_str());
        renderer.drawText(UI_10_FONT_ID, bodyX + (bodyW - lw) / 2, dy, l.c_str(), true);
        dy += subLH + 2;
      }
      // Show live navigation preview for the selected theme!
      const int ctrlY = boxY + boxH - 86;
      renderer.drawLine(bodyX + 16, ctrlY, bodyX + bodyW - 16, ctrlY, true);
      const std::string sideLine = std::string("Side: ") + curThemeSide;
      const std::string frontLine = std::string("Front: ") + curThemeFront;
      const auto sLines = renderer.wrappedText(SMALL_FONT_ID, sideLine.c_str(), bodyW - 32, 2);
      int cy = ctrlY + 8;
      for (const auto& l : sLines) {
        renderer.drawText(SMALL_FONT_ID, bodyX + 16, cy, l.c_str(), true);
        cy += smallLH + 1;
      }
      const auto fLines = renderer.wrappedText(SMALL_FONT_ID, frontLine.c_str(), bodyW - 32, 2);
      for (const auto& l : fLines) {
        if (cy + smallLH > boxY + boxH - 6) break;
        renderer.drawText(SMALL_FONT_ID, bodyX + 16, cy, l.c_str(), true);
        cy += smallLH + 1;
      }
      btn2 = "Next";
      btn3 = tr(STR_DIR_LEFT);
      btn4 = tr(STR_DIR_RIGHT);
    } else if (welcomeStep == 4) {
      int y = drawStepHeader("Reading style", "Side: Switch row  ·  Front < >: Change");
      const int pillH = 48;
      for (int r = 0; r < 2; ++r) {
        const bool sel = (setupRowIndex == r);
        renderer.drawRoundedRect(bodyX, y, bodyW, pillH, sel ? 2 : 1, 10, true);
        BaseTheme::drawPokeball(renderer, bodyX + 16, y + pillH / 2, sel ? 7 : 5, sel);
        const char* lbl = (r == 0) ? "Font" : "Size";
        std::string val = (r == 0) ? curFontName : curSizeName;
        if (sel) val = "< " + val + " >";
        const auto st = sel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        renderer.drawText(UI_10_FONT_ID, bodyX + 30, y + (pillH - subLH) / 2, lbl, true, st);
        const int vw = renderer.getTextWidth(UI_10_FONT_ID, val.c_str(), st);
        renderer.drawText(UI_10_FONT_ID, bodyX + bodyW - 14 - vw, y + (pillH - subLH) / 2, val.c_str(), true, st);
        y += pillH + 10;
      }
      // Live Reading Preview box rendered with the real selected built-in reader font & size!
      const int prevY = y + 6;
      const int prevH = std::max(100, bodyBottomY - prevY - 8);
      renderer.drawRoundedRect(bodyX, prevY, bodyW, prevH, 1, 12, true);
      renderer.drawText(SMALL_FONT_ID, bodyX + 14, prevY + 10, "LIVE PREVIEW", true, EpdFontFamily::BOLD);
      renderer.drawLine(bodyX + 14, prevY + 12 + smallLH + 4, bodyX + bodyW - 14, prevY + 12 + smallLH + 4, true);
      const int previewFont = SETTINGS.getBuiltInReaderFontId();
      const int previewLH = renderer.getLineHeight(previewFont);
      const auto sampleLines = renderer.wrappedText(
          previewFont, "A good book opens a quiet door to a whole new world.", bodyW - 28, 3);
      int py = prevY + 12 + smallLH + 14;
      for (const auto& l : sampleLines) {
        if (py + previewLH > prevY + prevH - 8) break;
        renderer.drawText(previewFont, bodyX + 14, py, l.c_str(), true);
        py += previewLH + 2;
      }
      btn2 = "Next";
      btn3 = tr(STR_DIR_LEFT);
      btn4 = tr(STR_DIR_RIGHT);
    } else if (welcomeStep == 5) {
      const int y = drawStepHeader("Connect to Wi-Fi", "For Public Libraries, Clock & Transfer");
      const int boxH = 160;
      const int boxY = y + std::max(12, (bodyBottomY - y - boxH) / 2);
      renderer.drawRoundedRect(bodyX, boxY, bodyW, boxH, 2, 14, true);
      BaseTheme::drawPokeball(renderer, bodyX + bodyW / 2, boxY + 34, 14, setupWifiSaved);
      const char* status = setupWifiSaved ? "Wi-Fi Saved!" : "Optional Step";
      const int stW = renderer.getTextWidth(UI_12_FONT_ID, status, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, bodyX + (bodyW - stW) / 2, boxY + 58, status, true, EpdFontFamily::BOLD);
      const char* hint = setupWifiSaved
                             ? "Your network is saved. Press Next to finish setup."
                             : "Press Wi-Fi to scan & connect, or Skip to set up later.";
      const auto hLines = renderer.wrappedText(UI_10_FONT_ID, hint, bodyW - 32, 2);
      int hy = boxY + 58 + renderer.getLineHeight(UI_12_FONT_ID) + 12;
      for (const auto& l : hLines) {
        const int lw = renderer.getTextWidth(UI_10_FONT_ID, l.c_str());
        renderer.drawText(UI_10_FONT_ID, bodyX + (bodyW - lw) / 2, hy, l.c_str(), true);
        hy += subLH + 2;
      }
      btn2 = "Wi-Fi";
      btn4 = setupWifiSaved ? "Next" : "Skip";
    } else {
      int y = drawStepHeader("You're all set!", "Ready to enjoy your X3");
      const int rowH = 44;
      char fontSummary[80];
      snprintf(fontSummary, sizeof(fontSummary), "%s · %s", curFontName, curSizeName);
      const char* sumLabels[4] = {"Name", "Theme", "Reading", "Wi-Fi"};
      const char* sumVals[4] = {curOwner, curThemeName, fontSummary, setupWifiSaved ? "Saved" : "Offline"};
      for (int i = 0; i < 4; ++i) {
        renderer.drawRoundedRect(bodyX, y, bodyW, rowH, 1, 10, true);
        BaseTheme::drawPokeball(renderer, bodyX + 14, y + rowH / 2, 5, true);
        renderer.drawText(UI_10_FONT_ID, bodyX + 28, y + (rowH - subLH) / 2, sumLabels[i], true, EpdFontFamily::BOLD);
        const std::string vVis = renderer.truncatedText(UI_10_FONT_ID, sumVals[i], bodyW / 2);
        const int vw = renderer.getTextWidth(UI_10_FONT_ID, vVis.c_str());
        renderer.drawText(UI_10_FONT_ID, bodyX + bodyW - 14 - vw, y + (rowH - subLH) / 2, vVis.c_str(), true);
        y += rowH + 10;
      }
      const int startY = std::min(bodyBottomY - 56, y + 10);
      renderer.fillRoundedRect(bodyX, startY, bodyW, 52, 14, Color::LightGray);
      renderer.drawRoundedRect(bodyX, startY, bodyW, 52, 2, 14, true);
      const char* goTxt = "Start Reading";
      const int gw = renderer.getTextWidth(UI_12_FONT_ID, goTxt, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, bodyX + (bodyW - gw) / 2,
                        startY + (52 - renderer.getLineHeight(UI_12_FONT_ID)) / 2, goTxt, true, EpdFontFamily::BOLD);
      btn2 = "Start";
    }

    // Running Pikachu advances step-by-step across the onboarding track (0% -> 100%)
    const float pct = static_cast<float>(welcomeStep - 1) * 100.0f / static_cast<float>(kTotalSteps - 1);
    BaseTheme::drawPikachuProgressTrack(renderer, cardX + 20, trackY, cardW - 40, pct, 1);

    const auto labels =
        (welcomeStep == 1) ? mappedInput.mapLabels("Skip", btn2, btn3, btn4)
                           : mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), btn2, btn3, btn4);
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(welcomeStep == 1 ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    return;
  }

  if (usesMinimalHomeInteraction()) {
    renderer.clearScreen();

    if (minimalMenuOpen) {
      GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding}, nullptr);
      const auto menuItems = buildMinimalMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
      GUI.drawButtonMenu(
          renderer, Rect{0, metrics.homeTopPadding, pageWidth, pageHeight - metrics.homeTopPadding},
          static_cast<int>(menuItems.size()), minimalMenuIndex,
          [&menuItems](int index) { return menuItems[index].label; },
          [&menuItems](int index) { return menuItems[index].icon; });
      if (showMinimalHomeButtonHints(mappedInput)) {
        const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), tr(STR_SELECT),
                                                  tr(STR_DIR_UP), tr(STR_DIR_DOWN));
        GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      }
      displayHomeBuffer();
      return;
    }

    bool bufferRestored = coverBufferStored && restoreCoverBuffer();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding}, nullptr);

    coverRectX = 0;
    coverRectY = metrics.homeTopPadding;
    coverRectW = pageWidth;
    coverRectH = metrics.homeCoverTileHeight;

    GUI.drawRecentBookCover(renderer, Rect{0, metrics.homeTopPadding, pageWidth, metrics.homeCoverTileHeight},
                            recentBooks, selectorIndex, coverRendered, coverBufferStored, bufferRestored,
                            std::bind(&HomeActivity::storeCoverBuffer, this),
                            hasAnyBookStats(currentBookStats) ? &currentBookStats : nullptr, currentBookProgressPercent,
                            &globalStats, currentBookChapterTitle.c_str());

    const int homeNavCount = minimalHomeNavCount(!recentBooks.empty());
    if (minimalHomeNavIndex >= homeNavCount) {
      minimalHomeNavIndex = homeNavCount - 1;
    }
    if (showMinimalHomeButtonHints(mappedInput)) {
      MinimalTheme::setHomeButtonHintSelection(minimalHomeNavIndex);
      GUI.drawButtonHints(renderer, tr(STR_MENU), tr(STR_BROWSE), tr(STR_SETTINGS_SHORT),
                          recentBooks.empty() ? "" : tr(STR_READ));
    }

    displayHomeBuffer();

    if (!firstRenderDone) {
      firstRenderDone = true;
    }

    if (!recentsLoaded && !recentsLoading) {
      recentsLoading = true;
      loadRecentCovers(metrics.homeCoverHeight);
    }
    return;
  }

  // Fast path: pre-rendered frames ready — memcpy + border overlay
  if (carouselFramesReady) {
    uint8_t* frameBuffer = renderer.getFrameBuffer();
    const int bookCount = static_cast<int>(recentBooks.size());
    const int centerIdx = bookCount > 0 ? std::clamp(lastCarouselBookIndex, 0, bookCount - 1) : 0;
    int slotIdx = gCarouselCache.findFrameSlot(centerIdx);

    if (frameBuffer && slotIdx < 0 && gCarouselCache.keyHash != 0 && bookCount > 0) {
      const int evictSlot = chooseCarouselEvictionSlot(centerIdx, bookCount);
      if (evictSlot >= 0 && loadCarouselFrameFromDisk(gCarouselCache.keyHash, bookCount, centerIdx, evictSlot)) {
        slotIdx = evictSlot;
      }
    }

    if (frameBuffer && slotIdx >= 0 && carouselFrames[slotIdx]) {
      memcpy(frameBuffer, carouselFrames[slotIdx], renderer.getBufferSize());
      LyraCarouselTheme::setPreRenderIndex(centerIdx);

      // Cached carousel frames include the header; redraw it so dynamic values
      // like battery percentage and clock are current for every restored frame.
      GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding}, nullptr);
      GUI.drawCarouselBorder(renderer, Rect{0, metrics.homeTopPadding, pageWidth, metrics.homeCoverTileHeight},
                             recentBooks, centerIdx, /*inCarouselRow=*/true);
      if (bookCount > 1) {
        BaseTheme::drawEdgeNavHints(renderer, '<', '>', metrics.homeTopPadding + metrics.homeCoverTileHeight / 2 - 20);
      }
      const auto menuItems = buildHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings);
      if (static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL) {
        static_cast<const LyraCarouselTheme&>(GUI).registerButtonMenuTouchTargets(renderer,
                                                                                  static_cast<int>(menuItems.size()));
      }
      if (static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL) {
        const int menuHighlightIndex =
            mappedInput.hasTouchHardware()
                ? carouselMenuTouchDownIndex
                : (menuItems.size() > 0 ? std::clamp(lastHomeMenuIndex, 0, menuItems.size() - 1) : -1);
        if (menuHighlightIndex >= 0) {
          static_cast<const LyraCarouselTheme&>(GUI).drawButtonMenuSelectionOverlay(
              renderer, static_cast<int>(menuItems.size()), menuHighlightIndex,
              [&menuItems](int index) { return menuItems[index].label; },
              [&menuItems](int index) { return menuItems[index].icon; });
        }
        const bool carBookFocused = splitTopBookFocused && !recentBooks.empty();
        const char* readLbl = carBookFocused ? tr(STR_READ) : "";
        const char* okLbl = carBookFocused ? "" : tr(STR_SELECT);
        const auto carLabels = mappedInput.mapLabels(readLbl, okLbl, tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
        GUI.drawButtonHints(renderer, carLabels.btn1, carLabels.btn2, carLabels.btn3, carLabels.btn4);
      }

      displayHomeBuffer();
      // E-ink refresh complete — pre-render the missing adjacent frame while idle.
      updateSlidingWindowCache(centerIdx, bookCount);
      if (!firstRenderDone) {
        firstRenderDone = true;
      }
      if (!recentsLoaded && !recentsLoading) {
        recentsLoading = true;
        loadRecentCovers(metrics.homeCoverHeight);
      }
      return;
    }
  }

  renderer.clearScreen();
  bool bufferRestored = coverBufferStored && restoreCoverBuffer();

  auto menuItems = buildSelectableHomeMenuItems(hasOpdsServers, hasReadingStats, hasBookmarks, hasClippings,
                                                metrics.homeContinueReadingInMenu && !recentBooks.empty());
  int homeCoverTileHeight = metrics.homeCoverTileHeight;
  if (SETTINGS.uiTheme == CrossPointSettings::UI_THEME::CLASSIC) {
    // Keep the four always-present actions clear of the button-hint strip on
    // shorter displays; any optional actions paginate below them.
    const int menuRows = std::min(4, static_cast<int>(menuItems.size()));
    const int requiredMenuHeight =
        metrics.verticalSpacing + menuRows * metrics.menuRowHeight + std::max(0, menuRows - 1) * metrics.menuSpacing;
    const int maxCoverHeight = pageHeight - metrics.buttonHintsHeight - metrics.homeTopPadding -
                               metrics.homeMenuTopOffset - requiredMenuHeight;
    homeCoverTileHeight = std::clamp(maxCoverHeight, 0, metrics.homeCoverTileHeight);
  }

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding},
                 metrics.homeContinueReadingInMenu && !recentBooks.empty() ? recentBooks[0].title.c_str() : nullptr);

  // Record the tile rect so storeCoverBuffer (called from the theme) knows
  // which sub-region of the framebuffer to snapshot. ~16 KB in Portrait
  // instead of the 48 KB full framebuffer the previous bind captured.
  coverRectX = 0;
  coverRectY = metrics.homeTopPadding;
  coverRectW = pageWidth;
  coverRectH = homeCoverTileHeight;

  const auto renderTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  const bool isCarouselTheme = renderTheme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const bool isSplitBookTheme = isPersistentSplitMenuTheme(renderTheme);

  // Sync stats & progress to the currently highlighted book card across all multi-book themes.
  const int activeBookIdx = getHighlightedBookIndex();
  const BookReadingStats* activeStats = hasAnyBookStats(currentBookStats) ? &currentBookStats : nullptr;
  float activeProgress = currentBookProgressPercent;
  if (bookStatsCached && activeBookIdx >= 0 && activeBookIdx < kMaxCachedBooks) {
    activeStats = hasAnyBookStats(cachedBookStats[activeBookIdx]) ? &cachedBookStats[activeBookIdx] : nullptr;
    activeProgress = cachedBookProgress[activeBookIdx];
  }

  const int menuSelectedIndex =
      isCarouselTheme && mappedInput.hasTouchHardware()
          ? carouselMenuTouchDownIndex
          : ((isSplitBookTheme || renderTheme == CrossPointSettings::UI_THEME::IPOD) && menuItems.size() > 0
                 ? std::clamp(lastHomeMenuIndex, 0, static_cast<int>(menuItems.size()) - 1)
                 : (selectorIndex - getHomeMenuSelectionOffset(recentBooks)));

  // Tell iPod Classic which left-menu section is highlighted so its Right LCD Pane updates LIVE!
  if (renderTheme == CrossPointSettings::UI_THEME::IPOD && menuSelectedIndex >= 0 &&
      menuSelectedIndex < static_cast<int>(menuItems.size())) {
    IpodTheme::setHomeSelectedMenu(menuItems[menuSelectedIndex].icon, menuItems[menuSelectedIndex].label);
  }

  // On iPod Classic, Home ALWAYS shows the live shrunk Right Pane preview (no book-deck mode on Home).
  if (renderTheme == CrossPointSettings::UI_THEME::IPOD) {
    IpodTheme::setHomeBookFocus(splitTopBookFocused && activeBookIdx >= 0);
  }
  const int coverSelectorIdx = renderTheme == CrossPointSettings::UI_THEME::IPOD
                                   ? (splitTopBookFocused ? activeBookIdx : -1)
                                   : ((isSplitBookTheme && activeBookIdx >= 0) ? activeBookIdx : selectorIndex);
  GUI.drawRecentBookCover(renderer, Rect{0, metrics.homeTopPadding, pageWidth, homeCoverTileHeight}, recentBooks,
                          coverSelectorIdx, coverRendered, coverBufferStored, bufferRestored,
                          std::bind(&HomeActivity::storeCoverBuffer, this), activeStats, activeProgress, &globalStats,
                          currentBookChapterTitle.c_str());

  const int menuStartY = metrics.homeTopPadding + homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int menuEndY = pageHeight - metrics.buttonHintsHeight;
  const int menuHeight = std::max(0, menuEndY - menuStartY);

  if (renderTheme == CrossPointSettings::UI_THEME::IPOD && recentBooks.size() > 1) {
    BaseTheme::drawEdgeNavHints(renderer, '^', 'v', metrics.homeTopPadding + homeCoverTileHeight / 2 - 16);
  } else if (isSplitBookTheme && recentBooks.size() > 1) {
    // Sleek < > edge hints right beside the book/card frame showing side buttons flip books.
    BaseTheme::drawEdgeNavHints(renderer, '<', '>', metrics.homeTopPadding + homeCoverTileHeight / 2 - 16);
  } else if (renderTheme == CrossPointSettings::UI_THEME::CLASSIC ||
             renderTheme == CrossPointSettings::UI_THEME::LYRA ||
             renderTheme == CrossPointSettings::UI_THEME::ROUNDEDRAFF ||
             renderTheme == CrossPointSettings::UI_THEME::ZEN) {
    // Subtle ^ / v edge hints on vertical Home themes (Classic, Lyra, RoundedRaff, Spidey)
    BaseTheme::drawEdgeNavHints(renderer, '^', 'v', metrics.homeTopPadding + homeCoverTileHeight / 2 - 16);
  }
  const bool usesHorizontalFrontLabels =
      isCarouselTheme || renderTheme == CrossPointSettings::UI_THEME::PIKACHU ||
      renderTheme == CrossPointSettings::UI_THEME::BOOK || renderTheme == CrossPointSettings::UI_THEME::ZEN ||
      renderTheme == CrossPointSettings::UI_THEME::PHOTO_ALBUM || renderTheme == CrossPointSettings::UI_THEME::MARIO;
  GUI.drawButtonMenu(
      renderer, Rect{0, menuStartY, pageWidth, menuHeight}, static_cast<int>(menuItems.size()), menuSelectedIndex,
      [&menuItems](int index) { return menuItems[index].label; },
      [&menuItems](int index) { return menuItems[index].icon; });

  // Public-Library-style On/Off switching buttons: ONLY Read or Select lights up based on active focus!
  const bool focusedOnBook =
      !recentBooks.empty() &&
      (((isSplitBookTheme || renderTheme == CrossPointSettings::UI_THEME::IPOD) && splitTopBookFocused) ||
       (!isSplitBookTheme && !metrics.homeContinueReadingInMenu && selectorIndex >= 0 &&
        selectorIndex < getVisibleRecentBookCount()));
  const char* readLabel = focusedOnBook ? tr(STR_READ) : "";
  const char* confirmLabel = focusedOnBook ? "" : tr(STR_SELECT);
  const std::string ipodLeftMenuLabel = std::string("< ") + tr(STR_MENU);
  const std::string ipodRightMenuLabel = std::string(tr(STR_MENU)) + " >";
  const auto labels =
      (renderTheme == CrossPointSettings::UI_THEME::IPOD)
          ? mappedInput.mapLabels("", focusedOnBook ? tr(STR_READ) : tr(STR_SELECT), ipodLeftMenuLabel.c_str(),
                                  ipodRightMenuLabel.c_str())
          : (usesHorizontalFrontLabels
                 ? mappedInput.mapLabels(readLabel, confirmLabel, tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT))
                 : mappedInput.mapLabels(readLabel, confirmLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN)));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  displayHomeBuffer();

  // Single-pass fast Home boot: run cover check right away without forcing an extra redundant refresh!
  if (!firstRenderDone) {
    firstRenderDone = true;
  }

  if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    loadRecentCovers(metrics.homeCoverHeight);
  }

  if (carouselWarmupPending && !carouselFramesReady) {
    // Resolve any missing cover thumbs first, then warm the carousel snapshot.
    // Cover generation needs more contiguous heap than the frame cache path.
    carouselWarmupPending = false;
    const bool showedWarmupProgress = preRenderCarouselFrames(true);
    if (carouselFramesReady || showedWarmupProgress) {
      requestUpdate();
    }
  }
}

void HomeActivity::renderCarouselFrame(int bookIdx, int slotIdx) {
  if (slotIdx < 0 || slotIdx >= kCarouselFrameCount) {
    LOG_ERR("HOME", "carousel: invalid frame slot %d", slotIdx);
    return;
  }
  uint8_t* frameBuffer = renderer.getFrameBuffer();
  if (!frameBuffer || !gCarouselCache.frames[slotIdx]) return;
  renderCarouselFrameToCurrentBuffer(bookIdx, nullptr, nullptr, nullptr);

  memcpy(gCarouselCache.frames[slotIdx], frameBuffer, renderer.getBufferSize());
  gCarouselCache.frameBookIdx[slotIdx] = bookIdx;
  carouselFrames[slotIdx] = gCarouselCache.frames[slotIdx];
}

void HomeActivity::updateSlidingWindowCache(int centerIdx, int bookCount) {
  (void)centerIdx;
  (void)bookCount;
  // The current carousel cache keeps one frame in RAM; other frames are paged
  // from the SD snapshot cache on demand in render().
}

void HomeActivity::onSelectBook(const std::string& path) {
  // renderCarouselFrame() uses the same static cache on the render task. Hold
  // its lock while invalidating so a book selection cannot free a destination
  // buffer midway through the snapshot copy.
  {
    RenderLock lock;
    gCarouselCache.invalidate();
    freeCarouselFrames();
  }
  if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
  }
  activityManager.goToReader(path);
}

void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }

void HomeActivity::onContinueReading() {
  if (recentBooks.empty()) return;

  const auto theme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  const bool multiBookTheme = theme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL ||
                              theme == CrossPointSettings::UI_THEME::PIKACHU ||
                              theme == CrossPointSettings::UI_THEME::BOOK ||
                              theme == CrossPointSettings::UI_THEME::PHOTO_ALBUM ||
                              theme == CrossPointSettings::UI_THEME::IPOD ||
                              theme == CrossPointSettings::UI_THEME::MARIO;
  const int bookIndex = multiBookTheme ? getHighlightedBookIndex() : 0;
  if (bookIndex >= 0 && bookIndex < static_cast<int>(recentBooks.size())) {
    onSelectBook(recentBooks[bookIndex].path);
  }
}

void HomeActivity::onRecentsOpen() { activityManager.goToRecentBooks(); }

void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }

void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }

void HomeActivity::onOpdsBrowserOpen() { activityManager.goToBrowser(); }

void HomeActivity::onReadingStatsOpen() {
  const int highlightedBookIdx = getHighlightedBookIndex();
  const std::string bookTitle =
      highlightedBookIdx >= 0 ? recentBooks[highlightedBookIdx].title : std::string(tr(STR_READING_STATS));
  const std::string bookPath = getCurrentBookPath();
  const std::string cachePath =
      FsHelpers::hasEpubExtension(bookPath) ? Epub::cachePathForFilePath(bookPath, "/.crosspoint") : std::string{};
  if (showAllDevicesStats) {
    startActivityForResult(std::make_unique<BookStatsActivity>(renderer, mappedInput, bookTitle, cachePath,
                                                               currentBookStats, currentBookProgressPercent, false, 0,
                                                               globalStats, allDevicesGlobalStats, true),
                           [this](const ActivityResult& result) {
                             mappedInput.suppressNextConfirmRelease();
                             const auto* statsResult = std::get_if<ReadingStatsResult>(&result.data);
                             if (statsResult && statsResult->changed) {
                               globalStats = GlobalReadingStats::load();
                               showAllDevicesStats = GlobalReadingStats::hasSyncedStats();
                               allDevicesGlobalStats =
                                   showAllDevicesStats ? GlobalReadingStats::loadAggregated(globalStats) : globalStats;
                               bookStatsCached = false;
                               updateHighlightedBookContext();
                             }
                             requestUpdate();
                           });
  } else {
    startActivityForResult(
        std::make_unique<BookStatsActivity>(renderer, mappedInput, bookTitle, cachePath, currentBookStats,
                                            currentBookProgressPercent, false, 0, globalStats, true),
        [this](const ActivityResult& result) {
          mappedInput.suppressNextConfirmRelease();
          const auto* statsResult = std::get_if<ReadingStatsResult>(&result.data);
          if (statsResult && statsResult->changed) {
            globalStats = GlobalReadingStats::load();
            showAllDevicesStats = GlobalReadingStats::hasSyncedStats();
            allDevicesGlobalStats = showAllDevicesStats ? GlobalReadingStats::loadAggregated(globalStats) : globalStats;
            bookStatsCached = false;
            updateHighlightedBookContext();
          }
          requestUpdate();
        });
  }
}

void HomeActivity::onSavedItemsOpen() {
  startActivityForResult(std::make_unique<SavedItemsHomeActivity>(renderer, mappedInput),
                         [this](const ActivityResult&) { requestUpdate(); });
}
