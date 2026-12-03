#include "SleepActivity.h"

#include <BitmapHelpers.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <JpegToBmpConverter.h>
#include <PNGdec.h>
#include <PngToBmpConverter.h>
#include <Xtc.h>
#ifndef SIMULATOR
#include <esp_system.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>

#include "../home/RecentBookProgress.h"
#include "../reader/BookStatsView.h"
#include "../reader/EpubReaderActivity.h"
#include "../reader/EpubReaderUtils.h"
#include "../reader/TxtReaderActivity.h"
#include "../reader/XtcReaderActivity.h"
#include "AppCapabilities.h"
#include "AppVersion.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ImageFolderIndex.h"
#include "RecentBooksStore.h"
#include "SleepCoverAssets.h"
#include "activities/reader/ReaderUtils.h"
#include "components/UITheme.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/ipod/IpodTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"
#include "images/CustomPhotoArt.h"
#include "images/Logo120.h"
#include "images/MoonIcon.h"
#include "util/QrUtils.h"

namespace {

constexpr bool TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH = true;
constexpr int sleepBuildInfoSideMargin = 20;

std::string trimWhitespace(std::string s) {
  size_t start = 0;
  while (start < s.size() &&
         (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
    start++;
  }
  size_t end = s.size();
  while (end > start &&
         (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
    end--;
  }
  return s.substr(start, end - start);
}

std::string extractPlainTextFromRtf(const std::string& raw) {
  // If user saved /qr.txt from macOS TextEdit as RTF ("{\rtf1...}"), extract URL or visible plain text cleanly.
  const size_t httpsPos = raw.find("https://");
  const size_t httpPos = raw.find("http://");
  const size_t urlPos = (httpsPos != std::string::npos) ? httpsPos : httpPos;
  if (urlPos != std::string::npos) {
    size_t end = urlPos;
    while (end < raw.size() && raw[end] != ' ' && raw[end] != '\t' && raw[end] != '\r' && raw[end] != '\n' &&
           raw[end] != '}' && raw[end] != '\\') {
      ++end;
    }
    if (end > urlPos) {
      return raw.substr(urlPos, end - urlPos);
    }
  }
  std::string out;
  int depth = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    const char c = raw[i];
    if (c == '{') {
      depth++;
    } else if (c == '}') {
      if (depth > 0) depth--;
    } else if (c == '\\') {
      if (i + 1 < raw.size() && (raw[i + 1] == '\\' || raw[i + 1] == '{' || raw[i + 1] == '}')) {
        if (depth <= 1) out.push_back(raw[i + 1]);
        ++i;
      } else {
        ++i;
        while (i < raw.size() && ((raw[i] >= 'a' && raw[i] <= 'z') || (raw[i] >= 'A' && raw[i] <= 'Z') ||
                                  (raw[i] >= '0' && raw[i] <= '9') || raw[i] == '-')) {
          ++i;
        }
        if (i < raw.size() && raw[i] != ' ') --i;
      }
    } else if (depth <= 1 && c != '\r' && c != '\n') {
      out.push_back(c);
    }
  }
  return trimWhitespace(out);
}

bool getLocalRtcDate(uint16_t& year, uint8_t& month, uint8_t& day) {
  static constexpr uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const auto isLeap = [](uint16_t y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); };
  const auto maxDay = [&](uint16_t y, uint8_t m) -> uint8_t {
    if (m < 1 || m > 12) return 30;
    return (m == 2 && isLeap(y)) ? 29 : kDays[m - 1];
  };
  uint8_t hour = 0;
  uint8_t minute = 0;
  if (!halClock.isAvailable() || !halClock.getDateTime(year, month, day, hour, minute) || year < 2000 || year > 2099 ||
      month < 1 || month > 12 || day < 1 || day > maxDay(year, month)) {
    return false;
  }
  const uint8_t biased = SETTINGS.clockUtcOffsetQ > 104 ? 104 : SETTINGS.clockUtcOffsetQ;
  const int offsetMinutes = (static_cast<int>(biased) - 48) * 15;
  const int totalMinutes = static_cast<int>(hour) * 60 + static_cast<int>(minute) + offsetMinutes;
  if (totalMinutes >= 1440) {
    if (day < maxDay(year, month)) {
      day++;
    } else {
      day = 1;
      if (month < 12) {
        month++;
      } else {
        month = 1;
        year++;
      }
    }
  } else if (totalMinutes < 0) {
    if (day > 1) {
      day--;
    } else {
      if (month > 1) {
        month--;
      } else {
        month = 12;
        year--;
      }
      day = maxDay(year, month);
    }
  }
  return true;
}

bool loadLockScreenQrPayload(std::string& titleOut, std::string& payloadOut) {
  titleOut.clear();
  payloadOut.clear();

  std::string raw = trimWhitespace(SETTINGS.lockScreenQrText);
  if (raw.empty()) {
    FsFile qrFile;
    if (Storage.openFileForRead("SLP", "/qr.txt", qrFile)) {
      char buf[513] = {};
      const int n = qrFile.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      qrFile.close();
      if (n > 0) {
        buf[n] = '\0';
        raw = trimWhitespace(buf);
      }
    }
  }
  if (raw.rfind("{\\rtf", 0) == 0) {
    raw = extractPlainTextFromRtf(raw);
  }
  if (raw.empty()) return false;

  // Optional "Label | https://..." syntax lets users give their shareable link a custom heading.
  const size_t sep = raw.find('|');
  if (sep != std::string::npos && sep > 0 && sep + 1 < raw.size()) {
    std::string left = trimWhitespace(raw.substr(0, sep));
    std::string right = trimWhitespace(raw.substr(sep + 1));
    if (!right.empty()) {
      titleOut = std::move(left);
      payloadOut = std::move(right);
      return true;
    }
  }
  payloadOut = std::move(raw);
  return true;
}

bool sleepCoverFilterInvertsGeneratedScreen() {
  return SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE;
}

void hideOverlayBatteryStrip(const GfxRenderer& renderer) {
  if (!SETTINGS.statusBarBattery) {
    return;
  }

  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);

  const int statusBarHeight = UITheme::getInstance().getStatusBarHeight();
  if (statusBarHeight <= 0) {
    return;
  }

  const int textY = renderer.getScreenHeight() - statusBarHeight - orientedMarginBottom - 4;
  const bool showBatteryPercentage =
      SETTINGS.hideBatteryPercentage == CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_NEVER;

  // Reserve the full left-side status indicator lane used by bookmark + battery.
  // This keeps chapter/progress text readable while removing the battery glance target.
  static constexpr int bookmarkReserveWidth = 13;  // bookmark width + gap from BaseTheme::drawStatusBar()
  static constexpr int batteryPercentSpacing = 4;  // matches BaseTheme::batteryPercentSpacing
  const int clearWidth =
      bookmarkReserveWidth + metrics.batteryWidth +
      (showBatteryPercentage ? batteryPercentSpacing + renderer.getTextWidth(SMALL_FONT_ID, "100%") : 0);
  const int clearHeight = std::max(renderer.getTextHeight(SMALL_FONT_ID), metrics.batteryHeight + 6);

  renderer.fillRect(metrics.statusBarHorizontalMargin + orientedMarginLeft + 1, textY, clearWidth, clearHeight, false);
}

// Context passed through PNGdec's decode() user-pointer to the per-scanline draw callback.
struct PngOverlayCtx {
  GfxRenderer* renderer;
  int screenW;
  int screenH;
  int srcWidth;
  int dstWidth;
  int dstX;
  int dstY;
  float yScale;
  int lastDstY;
  // Color-key transparency (tRNS chunk) for TRUECOLOR and GRAYSCALE images.
  // Initialized lazily on the first draw callback because tRNS is processed during decode(),
  // not during open() — so hasAlpha()/getTransparentColor() are only valid once decode() starts.
  // -2 = not yet read; -1 = no color key; >=0 = 0x00RRGGBB (TRUECOLOR) or low-byte gray.
  int32_t transparentColor;
  PNG* pngObj;  // for lazy-init of transparentColor on first callback
};

// PNGdec file I/O callbacks — mirror the pattern in PngToFramebufferConverter.cpp.
void* pngSleepOpen(const char* filename, int32_t* size) {
  FsFile* f = new FsFile();
  if (!Storage.openFileForRead("SLP", std::string(filename), *f)) {
    delete f;
    return nullptr;
  }
  *size = f->size();
  return f;
}
void pngSleepClose(void* handle) {
  FsFile* f = reinterpret_cast<FsFile*>(handle);
  if (f) {
    f->close();
    delete f;
  }
}
int32_t pngSleepRead(PNGFILE* pFile, uint8_t* pBuf, int32_t len) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  return f ? f->read(pBuf, len) : 0;
}
int32_t pngSleepSeek(PNGFILE* pFile, int32_t pos) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  if (!f) return -1;
  return f->seek(pos);
}

// Per-scanline draw callback for PNG overlay compositing.
// Transparent pixels (alpha < 128) are skipped so the reader page shows through.
// Opaque pixels are drawn in their grayscale brightness (dark → black, light → white).
int pngOverlayDraw(PNGDRAW* pDraw) {
  PngOverlayCtx* ctx = reinterpret_cast<PngOverlayCtx*>(pDraw->pUser);

  // Lazy-init: tRNS chunk is processed during decode() before any IDAT data, so by the time
  // the first draw callback fires, hasAlpha() / getTransparentColor() are already valid.
  if (ctx->transparentColor == -2) {
    const int pt = pDraw->iPixelType;
    ctx->transparentColor = (pDraw->iHasAlpha && (pt == PNG_PIXEL_TRUECOLOR || pt == PNG_PIXEL_GRAYSCALE))
                                ? static_cast<int32_t>(ctx->pngObj->getTransparentColor())
                                : -1;
  }

  const int destY = ctx->dstY + (int)(pDraw->y * ctx->yScale);
  if (destY == ctx->lastDstY) return 1;  // skip duplicate rows from Y scaling
  ctx->lastDstY = destY;
  if (destY < 0 || destY >= ctx->screenH) return 1;

  const int srcWidth = ctx->srcWidth;
  const int dstWidth = ctx->dstWidth;
  const uint8_t* pixels = pDraw->pPixels;
  const int pixelType = pDraw->iPixelType;
  const int hasAlpha = pDraw->iHasAlpha;

  int srcX = 0, error = 0;
  for (int dstX = 0; dstX < dstWidth; dstX++) {
    const int outX = ctx->dstX + dstX;
    if (outX >= 0 && outX < ctx->screenW) {
      uint8_t alpha = 255, gray = 0;
      switch (pixelType) {
        case PNG_PIXEL_TRUECOLOR_ALPHA: {
          const uint8_t* p = &pixels[srcX * 4];
          alpha = p[3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          break;
        }
        case PNG_PIXEL_GRAY_ALPHA:
          gray = pixels[srcX * 2];
          alpha = pixels[srcX * 2 + 1];
          break;
        case PNG_PIXEL_TRUECOLOR: {
          const uint8_t* p = &pixels[srcX * 3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          // tRNS color-key: if pixel matches the designated transparent color, skip it
          if (ctx->transparentColor >= 0 && p[0] == (uint8_t)((ctx->transparentColor >> 16) & 0xFF) &&
              p[1] == (uint8_t)((ctx->transparentColor >> 8) & 0xFF) &&
              p[2] == (uint8_t)(ctx->transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        }
        case PNG_PIXEL_GRAYSCALE:
          gray = pixels[srcX];
          // tRNS color-key: transparent gray value stored in low byte
          if (ctx->transparentColor >= 0 && gray == (uint8_t)(ctx->transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        case PNG_PIXEL_INDEXED:
          if (pDraw->pPalette) {
            const uint8_t idx = pixels[srcX];
            const uint8_t* p = &pDraw->pPalette[idx * 3];
            gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
            if (hasAlpha) alpha = pDraw->pPalette[768 + idx];
          }
          break;
        default:
          gray = pixels[srcX];
          break;
      }

      if (alpha >= 128) {
        const auto mode = ctx->renderer->getRenderMode();
        if (mode == GfxRenderer::BW) {
          ctx->renderer->drawPixel(outX, destY, gray < 128);  // true = black, false = white
        } else {
          const auto pixel =
              grayPlanePixel(gray >> 6, mode == GfxRenderer::GRAYSCALE_MSB, ctx->renderer->grayPlanesAreAbsolute());
          if (pixel.write) ctx->renderer->drawPixel(outX, destY, pixel.black);
        }
      }
      // alpha < 128: transparent — leave the reader page pixel intact
    }

    // Bresenham-style X stepping (handles downscaling; 1:1 when srcWidth == dstWidth)
    error += srcWidth;
    while (error >= dstWidth) {
      error -= dstWidth;
      srcX++;
    }
  }
  return 1;
}

std::string filenameFromPath(const std::string& path) {
  const size_t lastSlash = path.find_last_of('/');
  return lastSlash == std::string::npos ? path : path.substr(lastSlash + 1);
}

std::string recentTitleForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book = std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) {
    return candidate.path == path && !candidate.title.empty();
  });
  return book == books.end() ? std::string{} : book->title;
}

std::string resolveSleepBookPath(const std::string& currentBookPath) {
  if (!currentBookPath.empty()) return currentBookPath;
  if (!APP_STATE.openEpubPath.empty()) return APP_STATE.openEpubPath;
  RECENT_BOOKS.ensureLoaded();
  const auto& books = RECENT_BOOKS.getBooks();
  return books.empty() ? std::string{} : books[0].path;
}

void drawSleepMatteFrame(const GfxRenderer& renderer, const bool black = true) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  int t = 0, r = 0, b = 0, l = 0;
  renderer.getOrientedViewableTRBL(&t, &r, &b, &l);
  const int mx = 12;
  const int my = 12;
  renderer.drawRoundedRect(l + mx, t + my, std::max(40, w - l - r - mx * 2), std::max(40, h - t - b - my * 2), 1, 14,
                           black);
}

RecentBook recentBookForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book =
      std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) { return candidate.path == path; });
  if (book != books.end()) {
    return *book;
  }

  RecentBook loadedBook = RECENT_BOOKS.getDataFromBook(path);
  if (loadedBook.title.empty()) {
    loadedBook.title = filenameFromPath(path);
  }
  return loadedBook;
}

std::string bookStatsCachePathFor(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    return Epub::cachePathForFilePath(path, "/.crosspoint");
  }
  if (FsHelpers::hasXtcExtension(path)) {
    return Xtc(path, "/.crosspoint").getCachePath();
  }
  return {};
}

BookReadingStats loadBookStatsForPath(const std::string& path) {
  const std::string cachePath = bookStatsCachePathFor(path);
  if (cachePath.empty()) {
    return BookReadingStats{};
  }
  return BookReadingStats::load(cachePath);
}

std::string loadChapterTitleForPath(const std::string& path) {
  if (!FsHelpers::hasEpubExtension(path)) {
    return {};
  }

  Epub epub(path, "/.crosspoint");
  if (!epub.load(false, true, Epub::XLocationLoadMode::Skip)) {
    return {};
  }

  EpubReaderUtils::Progress progress;
  if (!EpubReaderUtils::loadProgress(epub, progress, "SLP")) {
    return {};
  }

  const auto spineItem = epub.getSpineItem(progress.spineIndex);
  if (spineItem.tocIndex < 0) {
    return {};
  }

  const auto tocItem = epub.getTocItem(spineItem.tocIndex);
  return tocItem.title;
}

enum class OverlayDrawResult : uint8_t { NotFound, Drawn, Failed };

enum class SleepImageMode : uint8_t { Custom, Overlay };

struct SleepImageSelection {
  std::string path;
  bool isPng = false;
};

bool isBmpSleepImagePath(const std::string& path) { return FsHelpers::hasBmpExtension(path); }

bool isPngSleepImagePath(const std::string& path) { return FsHelpers::hasPngExtension(path); }

bool tryOpenSleepDirectory(FsFile& dir, std::string& sleepDir, const std::string& candidate) {
  if (candidate.empty()) {
    return false;
  }

  dir = Storage.open(candidate.c_str());
  if (dir && dir.isDirectory()) {
    sleepDir = candidate;
    return true;
  }

  if (dir) {
    dir.close();
  }
  return false;
}

bool resolvePreferredSleepDirectory(std::string& sleepDir) {
  sleepDir.clear();

  const auto folderExists = [&sleepDir](const std::string& candidate) {
    if (candidate.empty() || !Storage.exists(candidate.c_str())) return false;
    sleepDir = candidate;
    return true;
  };

  if (folderExists(APP_STATE.preferredSleepFolderPath)) return true;

  if (!APP_STATE.preferredSleepFolderPath.empty()) {
    LOG_INF("SLP", "Preferred sleep folder missing, falling back: %s", APP_STATE.preferredSleepFolderPath.c_str());
  }

  char defaultSleepDir[16];
  if (FsHelpers::resolveRootDirectoryIgnoreCase("/.sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
      folderExists(defaultSleepDir)) {
    return true;
  }
  return FsHelpers::resolveRootDirectoryIgnoreCase("/sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
         folderExists(defaultSleepDir);
}

bool openPreferredSleepDirectory(FsFile& dir, std::string& sleepDir) {
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  return tryOpenSleepDirectory(dir, sleepDir, sleepDir);
}

bool selectPinnedSleepImage(SleepImageMode mode, SleepImageSelection& selection) {
  const std::string& favorite = APP_STATE.favoriteSleepImagePath;
  if (favorite.empty()) {
    return false;
  }

  if (!Storage.exists(favorite.c_str())) {
    LOG_INF("SLP", "Pinned sleep image missing, falling back: %s", favorite.c_str());
    return false;
  }

  if (isBmpSleepImagePath(favorite)) {
    selection.path = favorite;
    selection.isPng = false;
    return true;
  }

  if (isPngSleepImagePath(favorite)) {
    if (mode == SleepImageMode::Overlay) {
      selection.path = favorite;
      selection.isPng = true;
      return true;
    }

    LOG_INF("SLP", "Pinned PNG sleep image requires Page Overlay mode, falling back: %s", favorite.c_str());
    return false;
  }

  LOG_ERR("SLP", "Pinned sleep image has unsupported extension: %s", favorite.c_str());
  return false;
}

bool selectRandomSleepImage(SleepImageMode mode, SleepImageSelection& selection, bool validateBmpHeaders = false,
                            bool bmpOnly = false) {
  FsFile dir;
  std::string sleepDir;
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  const bool allowPng = mode == SleepImageMode::Overlay && !bmpOnly;
  ImageFolderIndex::Selection indexedSelection;
  if (ImageFolderIndex::select(sleepDir, allowPng, validateBmpHeaders, APP_STATE.recentSleepImages,
                               CrossPointState::SLEEP_RECENT_COUNT, APP_STATE.recentSleepPos, APP_STATE.recentSleepFill,
                               std::min(APP_STATE.recentSleepFill, CrossPointState::SLEEP_RECENT_COUNT),
                               indexedSelection)) {
    selection.path = std::move(indexedSelection.path);
    selection.isPng = indexedSelection.isPng;
    APP_STATE.pushRecentSleep(indexedSelection.index);
    APP_STATE.saveToFile();
    return true;
  }

  // Cache creation is best-effort. Reopen the directory only for the legacy
  // reservoir fallback when the cache could not be loaded or written.
  if (!openPreferredSleepDirectory(dir, sleepDir)) return false;

  // Keep one reservoir for every candidate and one that excludes recent images.
  // This avoids holding the whole directory in RAM or opening every BMP just to
  // parse its header before picking one.
  std::string nonRecentPath;
  uint16_t candidateCount = 0;
  uint16_t selectedIndex = 0;
  uint16_t nonRecentCount = 0;
  uint16_t nonRecentIndex = 0;
  const uint8_t recentWindow = std::min(APP_STATE.recentSleepFill, CrossPointState::SLEEP_RECENT_COUNT);
  const auto setSleepImagePath = [&](std::string& path, std::string_view filename) {
    path = sleepDir;
    path += '/';
    path.append(filename.data(), filename.size());
  };
  char name[500];
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) {
      file.close();
      continue;
    }

    file.getName(name, sizeof(name));
    const std::string_view filename(name);
    if (filename.empty() || filename.front() == '.') {
      file.close();
      continue;
    }

    const bool isBmp = FsHelpers::hasBmpExtension(filename);
    const bool isPng = allowPng && FsHelpers::hasPngExtension(filename);
    if (!isBmp && !isPng) {
      file.close();
      continue;
    }

    // The normal path defers this SD read until after selection so folders with
    // many wallpapers stay fast. Only use the slower validation pass after a
    // selected BMP failed to render.
    if (isBmp && validateBmpHeaders) {
      Bitmap bitmap(file);
      const BmpReaderError parseResult = bitmap.parseHeaders();
      if (parseResult != BmpReaderError::Ok) {
        LOG_ERR("SLP", "Skipping invalid BMP sleep image %s/%.*s: %s", sleepDir.c_str(),
                static_cast<int>(filename.size()), filename.data(), Bitmap::errorToString(parseResult));
        file.close();
        continue;
      }
    }

    if (candidateCount == UINT16_MAX) {
      file.close();
      continue;
    }

    candidateCount++;
    const uint16_t candidateIndex = candidateCount - 1;
    if (random(candidateCount) == 0) {
      setSleepImagePath(selection.path, filename);
      selectedIndex = candidateIndex;
    }

    if (!APP_STATE.isRecentSleep(candidateIndex, recentWindow)) {
      nonRecentCount++;
      if (random(nonRecentCount) == 0) {
        setSleepImagePath(nonRecentPath, filename);
        nonRecentIndex = candidateIndex;
      }
    }
    file.close();
  }
  dir.close();

  if (candidateCount == 0) {
    return false;
  }

  if (nonRecentCount > 0) {
    selection.path = std::move(nonRecentPath);
    selectedIndex = nonRecentIndex;
  }

  // With fewer images than the recent-history window, every candidate can be
  // recent. Fall back to the all-candidates reservoir so a custom sleep screen
  // still renders.
  APP_STATE.pushRecentSleep(selectedIndex);
  APP_STATE.saveToFile();
  selection.isPng = FsHelpers::hasPngExtension(selection.path);
  return true;
}

}  // namespace

void SleepActivity::onEnter() {
  Activity::onEnter();
  const bool renderQuickResume =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);

  // Sleep screens draw directly, outside ActivityManager's normal render path.
  // Quick Resume retains the current screen, so preserve its Night Mode output;
  // generated sleep screens continue to use their normal polarity.
  display.setInverted(renderQuickResume && SETTINGS.screenInverted != 0);

  if (renderQuickResume) {
    return renderLastScreenSleepScreen();
  }

  const auto sleepScreen = SETTINGS.sleepScreen;
  const bool sleepScreenUsesRecentBooks = sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::THEME_MATCH ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TYPOGRAPHY_QUOTE ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::IPOD_PLAYER ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::RETRO_STAGE ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::POKEBALL ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::SPECIAL ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::SPIDEY ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::BOOKSHELF_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::PHOTO_ALBUM_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::CLASSIC_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_EXTENDED_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_CAROUSEL_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::DINO_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TCG_CARD_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::SLEEP_SPIDEY ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_PIKACHU ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_SPIDEY;
  if (sleepScreenUsesRecentBooks) {
    RECENT_BOOKS.ensureLoaded();
  }

  overlayBackgroundBufferStored =
      sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY && renderer.storeBwBuffer();

  // Skip redundant "Entering sleep..." popup on instant generated sleep screens for faster sleep!
  const bool showSleepPopup = !BoardConfig::isX4Pro() && !CROSSINK_APP_DEVICE_X4CLASSIC &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::CALENDAR &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::QR_CODE &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::THEME_MATCH &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_PIKACHU &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_SPIDEY &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::DINO_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::TCG_CARD_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::SLEEP_SPIDEY &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::TYPOGRAPHY_QUOTE &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::IPOD_PLAYER &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::RETRO_STAGE &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::POKEBALL &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::SPECIAL &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::SPIDEY &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::BOOKSHELF_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::PHOTO_ALBUM_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::CLASSIC_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_EXTENDED_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_CAROUSEL_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP &&
                              sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::BLANK;
  // Show the popup in the orientation that was visible before reader exit restores
  // global settings. Reset to portrait afterwards so sleep screen layout stays unchanged.
  if (APP_STATE.lastSleepFromReader) {
    if (showSleepPopup) {
      renderer.setOrientation(sleepPopupOrientation);
      GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
    }
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  } else if (showSleepPopup) {
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
  }

  switch (sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BLANK):
      return renderBlankSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM):
      return renderCustomSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER):
      return renderCoverSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      if (APP_STATE.lastSleepFromReader) {
        return renderCoverSleepScreen();
      } else {
        return renderCustomSleepScreen();
      }
    case (CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY):
      return renderOverlaySleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BOOKSHELF_SLEEP):
      return renderBookshelfSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CLASSIC_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_EXTENDED_SLEEP):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::LYRA_CAROUSEL_SLEEP):
      return renderThemeMirrorSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CALENDAR):
      return renderCalendarSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::QR_CODE):
      return renderQrSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::THEME_MATCH):
      return renderThemeMatchSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_PIKACHU):
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderCharacterPolaroidSleepScreen(false);
#else
      return renderDefaultSleepScreen();
#endif
    case (CrossPointSettings::SLEEP_SCREEN_MODE::POLAROID_SPIDEY):
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderCharacterPolaroidSleepScreen(true);
#else
      return renderDefaultSleepScreen();
#endif
    case (CrossPointSettings::SLEEP_SCREEN_MODE::DINO_SLEEP):
      return renderDinoSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::TYPOGRAPHY_QUOTE):
      return renderTypographyQuoteSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::IPOD_PLAYER):
      return renderIpodPlayerSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::RETRO_STAGE):
      return renderRetroStageSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::POKEBALL):
      return renderPokeballSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::TCG_CARD_SLEEP):
      return renderTcgCardSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::SLEEP_SPIDEY):
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderSpideySleepScreen();
#else
      return renderThemeMirrorSleepScreen();
#endif
    case (CrossPointSettings::SLEEP_SCREEN_MODE::SPECIAL):
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderSpecialSleepScreen();
#else
      return renderPokeballSleepScreen();
#endif
    case (CrossPointSettings::SLEEP_SCREEN_MODE::SPIDEY):
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderSpideySleepScreen();
#else
      return renderThemeMirrorSleepScreen();
#endif
    case (CrossPointSettings::SLEEP_SCREEN_MODE::PHOTO_ALBUM_SLEEP):
      return renderPhotoAlbumSleepScreen();
    default:
      return renderDefaultSleepScreen();
  }
}

void SleepActivity::renderCustomSleepScreen() const {
  const auto tryRenderSelection = [this](const SleepImageSelection& selection) {
    FsFile file;
    if (!Storage.openFileForRead("SLP", selection.path, file)) {
      LOG_ERR("SLP", "Failed to open custom sleep image: %s", selection.path.c_str());
      return false;
    }

    LOG_INF("SLP", "Loading custom sleep image: %s", selection.path.c_str());
    // Use image-specific gray levels only when the panel accepts complete planes.
    Bitmap bitmap(file, true,
                  renderer.supportsAbsoluteGrayscale() &&
                      SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER);
    const BmpReaderError parseResult = bitmap.parseHeaders();
    if (parseResult != BmpReaderError::Ok) {
      LOG_ERR("SLP", "Failed to parse custom sleep BMP %s: %s", selection.path.c_str(),
              Bitmap::errorToString(parseResult));
      file.close();
      return false;
    }

    const bool success = renderBitmapSleepScreen(bitmap);
    file.close();
    return success;
  };

  SleepImageSelection selection;
  if (selectPinnedSleepImage(SleepImageMode::Custom, selection) && tryRenderSelection(selection)) {
    return;
  }

  if (selectRandomSleepImage(SleepImageMode::Custom, selection) && tryRenderSelection(selection)) {
    return;
  }

  // A corrupt BMP should not make an otherwise valid custom folder fall back
  // to the dark default screen. Re-scan only on this error path and choose
  // from the files whose headers are valid.
  if (!selection.path.empty() && selectRandomSleepImage(SleepImageMode::Custom, selection, true) &&
      tryRenderSelection(selection)) {
    return;
  }

  // Look for sleep.bmp on the root of the sd card to determine if we should
  // render a custom sleep screen instead of the default.
  FsFile file;
  if (Storage.openFileForRead("SLP", "/sleep.bmp", file)) {
    Bitmap bitmap(file, true,
                  renderer.supportsAbsoluteGrayscale() &&
                      SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      const bool success = renderBitmapSleepScreen(bitmap);
      file.close();
      if (success) return;
    }
  }

  file.close();
  renderDefaultSleepScreen();
}

// Sleep screens paint with a single HALF refresh (stock parity): the OEM X4
// firmware's only clean refresh in normal operation is the single-pass 0xD7
// sequence, used once for the sleep image. It never runs the multi-flash GC
// waveform (0xF7) that FULL_REFRESH selects (#2471's blinking complaint).
void SleepActivity::renderDefaultSleepScreen() const {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  int t = 0, r = 0, b = 0, l = 0;
  renderer.getOrientedViewableTRBL(&t, &r, &b, &l);

  const int frameX = l + 22;
  const int frameY = t + 26;
  const int frameW = std::max(120, pageWidth - l - r - 44);
  const int frameH = std::max(160, pageHeight - t - b - 52);

  renderer.clearScreen();
  // Gallery matte double-frame matching Calendar & QR sleep screens
  renderer.drawRoundedRect(frameX, frameY, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(frameX + 6, frameY + 6, frameW - 12, frameH - 12, 1, 13, true);

  // Top micro-strip: Status Name (left) + Battery % (right)
  const int padX = 22;
  const int topY = frameY + 20;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  if (SETTINGS.statusBarName[0] != '\0') {
    const std::string owner = renderer.truncatedText(SMALL_FONT_ID, SETTINGS.statusBarName, frameW / 2, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, frameX + padX, topY, owner.c_str(), true, EpdFontFamily::BOLD);
  }
  char battBuf[16];
  snprintf(battBuf, sizeof(battBuf), "%u%%", static_cast<unsigned>(powerManager.getBatteryPercentage()));
  const int battW = renderer.getTextWidth(SMALL_FONT_ID, battBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, frameX + frameW - padX - battW, topY, battBuf, true, EpdFontFamily::BOLD);
  renderer.drawLine(frameX + padX, topY + smallH + 10, frameX + frameW - padX, topY + smallH + 10, true);

  // Center framed emblem + bold CrossInk title + crisp SLEEPING pill
  const int emblemSize = 152;
  const int emblemX = frameX + (frameW - emblemSize) / 2;
  const int emblemY = frameY + frameH / 2 - emblemSize / 2 - 44;
  renderer.drawRoundedRect(emblemX, emblemY, emblemSize, emblemSize, 2, 22, true);
  renderer.drawImage(Logo120, emblemX + (emblemSize - 120) / 2, emblemY + (emblemSize - 120) / 2, 120, 120);

  const int titleY = emblemY + emblemSize + 24;
  renderer.drawCenteredText(UI_12_FONT_ID, titleY, tr(STR_CROSSINK), true, EpdFontFamily::BOLD);

  const char* sleepLbl = tr(STR_SLEEPING);
  const int pillW = renderer.getTextWidth(SMALL_FONT_ID, sleepLbl, EpdFontFamily::BOLD) + 28;
  const int pillH = smallH + 10;
  const int pillX = frameX + (frameW - pillW) / 2;
  const int pillY = titleY + renderer.getLineHeight(UI_12_FONT_ID) + 14;
  renderer.fillRoundedRect(pillX, pillY, pillW, pillH, pillH / 2, Color::Black);
  renderer.drawText(SMALL_FONT_ID, pillX + 14, pillY + 5, sleepLbl, false, EpdFontFamily::BOLD);

  // Optional user-defined Sleep Text at the bottom (no firmware version clutter!)
  if (SETTINGS.sleepScreenText[0] != '\0') {
    const int textMaxW = frameW - padX * 2;
    const auto lines = renderer.wrappedText(UI_10_FONT_ID, SETTINGS.sleepScreenText, textMaxW, 2);
    const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
    const int blockH = static_cast<int>(lines.size()) * lineH;
    const int footTopY = frameY + frameH - 22 - blockH;
    renderer.drawLine(frameX + padX, footTopY - 12, frameX + frameW - padX, footTopY - 12, true);
    int ly = footTopY;
    for (const auto& l : lines) {
      renderer.drawCenteredText(UI_10_FONT_ID, ly, l.c_str(), true);
      ly += lineH;
    }
  }

  // Make sleep screen dark unless light is selected in settings
  const bool lightSleepScreen = SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT;
  if (!lightSleepScreen) {
    renderer.invertScreen();
  }

  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

bool SleepActivity::renderBitmapSleepScreen(Bitmap& bitmap) const {
  int x, y;
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  float cropX = 0, cropY = 0;

  // Keep error diffusion on the screen-sized grid. Resampling an already
  // dithered source makes the source pattern alias into regular seams.
  if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::FIT &&
      (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight)) {
    const float scale = std::min(static_cast<float>(pageWidth) / bitmap.getWidth(),
                                 static_cast<float>(pageHeight) / bitmap.getHeight());
    const int targetWidth = static_cast<int>(std::floor((bitmap.getWidth() - 1) * scale)) + 1;
    const int targetHeight = static_cast<int>(std::floor((bitmap.getHeight() - 1) * scale)) + 1;
    bitmap.setDitheredOutputSize(targetWidth, targetHeight);
  }

  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    // image will scale, make sure placement is right
    float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);

    if (ratio > screenRatio) {
      // image wider than viewport ratio, scaled down image needs to be centered vertically
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropX = 1.0f - (screenRatio / ratio);
        ratio = (1.0f - cropX) * static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      }
      x = 0;
      y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
    } else {
      // image taller than viewport ratio, scaled down image needs to be centered horizontally
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropY = 1.0f - (ratio / screenRatio);
        ratio = static_cast<float>(bitmap.getWidth()) / ((1.0f - cropY) * static_cast<float>(bitmap.getHeight()));
      }
      x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
      y = 0;
    }
  } else {
    // center the image
    x = (pageWidth - bitmap.getWidth()) / 2;
    y = (pageHeight - bitmap.getHeight()) / 2;
  }

  renderer.clearScreen();

  const bool hasGreyscale = bitmap.hasGreyscale() &&
                            SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;

  if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY)) return false;

  if (SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE) {
    renderer.invertScreen();
  }

  // On Custom photo sleep screens, show a clean high-contrast "SLEEPING" pill (matching "POWERED OFF" on custom Power Off)
  const bool isCustomPhotoSleep =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM ||
      (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM && !APP_STATE.lastSleepFromReader);
  auto drawCustomSleepBadge = [&](const bool maskOverlayGrayOnly) {
    if (!isCustomPhotoSleep) return;
    // Always display clean "SLEEPING" on Custom photo sleep screens (matching "POWERED OFF" on Custom Power Off);
    // custom sleepScreenText applies only to themed sleep screens.
    const char* badge = "SLEEPING";
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, badge, EpdFontFamily::BOLD);
    const int pw = tw + 28;
    const int ph = 28;
    const int px = (pageWidth - pw) / 2;
    const int py = pageHeight - ph - 20;
    if (maskOverlayGrayOnly) {
      // On overlay grayscale planes (absolute==false), bit=0 (Black) keeps the crisp white B/W pill untouched!
      renderer.fillRoundedRect(px, py, pw, ph, 13, Color::Black);
      return;
    }
    renderer.fillRoundedRect(px, py, pw, ph, 13, Color::White);
    renderer.drawRoundedRect(px, py, pw, ph, 2, 13, true);
    renderer.drawText(SMALL_FONT_ID, px + 14, py + (ph - renderer.getLineHeight(SMALL_FONT_ID)) / 2, badge, true,
                      EpdFontFamily::BOLD);
  };
  drawCustomSleepBadge(false);

  if (!hasGreyscale) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
    return true;
  }

  // Prefer the Direct waveform where the panel implements it: it folds the B/W
  // base into the grayscale pass rather than pushing a separate base refresh
  // first. Keep `absolute` on the Absolute probe alone so it matches what the
  // callers pass to SleepCoverAssets and the Bitmap dither/level mode; Direct
  // is only ever an upgrade on top of it, never a substitute.
  const bool absolute = renderer.supportsAbsoluteGrayscale();
  const bool direct = absolute && renderer.supportsDirectGrayscale();
  if (absolute) {
    if (!(direct ? renderer.displayDirectGrayscaleBase() : renderer.displayAbsoluteGrayscaleBase())) return false;
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    if (bitmap.rewindToData() != BmpReaderError::Ok) {
      LOG_ERR("SLP", "Failed to rewind sleep image");
      renderer.setRenderMode(GfxRenderer::BW);
      return false;
    }
    // Absolute white margins must be present in both complete planes.
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY)) {
      renderer.setRenderMode(GfxRenderer::BW);
      return false;
    }
    drawCustomSleepBadge(!absolute);
    if (mode == GfxRenderer::GRAYSCALE_LSB)
      renderer.copyGrayscaleLsbBuffers();
    else
      renderer.copyGrayscaleMsbBuffers();
  }
  renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  renderer.setRenderMode(GfxRenderer::BW);
  return true;
}

void SleepActivity::renderCoverSleepScreen() const {
  void (SleepActivity::*renderNoCoverSleepScreen)() const;
  switch (SETTINGS.sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      renderNoCoverSleepScreen = &SleepActivity::renderCustomSleepScreen;
      break;
    default:
      renderNoCoverSleepScreen = &SleepActivity::renderDefaultSleepScreen;
      break;
  }

  const std::string path = resolveSleepBookPath(currentBookPath);
  if (path.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  const bool absolute = renderer.supportsAbsoluteGrayscale() &&
                        SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
  bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  std::string coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, absolute);
  if (coverBmpPath.empty() && SleepCoverAssets::prepareFullCoverForPath(path, cropped, &renderer, absolute)) {
    coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, absolute);
  }
  if (coverBmpPath.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  FsFile file;
  if (Storage.openFileForRead("SLP", coverBmpPath, file)) {
    Bitmap bitmap(file, absolute, absolute);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Rendering sleep cover: %s", coverBmpPath.c_str());
      const bool success = renderBitmapSleepScreen(bitmap);
      file.close();
      if (success) return;
    }
  }

  file.close();
  return (this->*renderNoCoverSleepScreen)();
}

namespace {
// Helper: draw a book cover cleanly inside (boxX, boxY, boxW, boxH) at exact original aspect ratio (NO stretching!).
// Uses BaseTheme::resolveBookCoverBmpPath (handles exact, EPUB adaptive _fit, full cover & cross-theme caches)
// and indexes on demand once if missing so every book with cover art displays it reliably.
bool drawSleepBookCoverFitted(const GfxRenderer& renderer, const RecentBook& book, const std::string& bookPath,
                              int boxX, int boxY, int boxW, int boxH, bool allowUpscale = true,
                              bool allowGenerate = true) {
  RecentBook queryBook = book;
  if (queryBook.path.empty() && !bookPath.empty()) {
    queryBook.path = bookPath;
  }
  const int activeThemeH = UITheme::getInstance().getMetrics().homeCoverHeight;
  std::string coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, boxW, boxH);
  if (coverPath.empty() && activeThemeH != boxH) {
    coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, 0, activeThemeH);
  }

  // Index & cache cover on demand if none exists yet (fast on all future sleeps!)
  if (coverPath.empty() && allowGenerate && !queryBook.path.empty() && Storage.exists(queryBook.path.c_str())) {
    if (SleepCoverAssets::prepareDashboardCoverForPath(queryBook.path, &renderer)) {
      coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, DashboardMetrics::homeCoverImageWidth,
                                                     DashboardMetrics::homeCoverImageHeight);
    }
    if (coverPath.empty() && SleepCoverAssets::prepareFullCoverForPath(queryBook.path, false, &renderer, false)) {
      coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, boxW, boxH);
    }
  }

  if (coverPath.empty()) return false;
  FsFile file;
  if (!Storage.openFileForRead("SLP", coverPath, file)) return false;
  Bitmap bitmap(file, true);
  bool ok = false;
  if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
    (void)allowUpscale;
    ok = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, boxX, boxY, boxW, boxH, true, 0, false);
  }
  file.close();
  return ok;
}

// Draws the real book cover if available, or a crisp typographic hardcover book jacket (NEVER an empty box!).
void drawSleepBookCoverOrJacket(const GfxRenderer& renderer, const RecentBook& book, const std::string& bookPath,
                                float pct, int boxX, int boxY, int boxW, int boxH, bool allowUpscale = true,
                                int cornerRadius = 6) {
  if (drawSleepBookCoverFitted(renderer, book, bookPath, boxX, boxY, boxW, boxH, allowUpscale)) {
    return;
  }
  // Keep authentic 2:3 book proportion inside the allotted box
  int jW = boxW;
  int jH = boxH;
  if (jW * 3 > jH * 2) {
    jW = std::max(48, (jH * 2) / 3);
  } else {
    jH = std::max(64, (jW * 3) / 2);
  }
  const int jX = boxX + (boxW - jW) / 2;
  const int jY = boxY + (boxH - jH) / 2;
  RecentBook displayBook = book;
  if (displayBook.path.empty()) displayBook.path = bookPath;
  BaseTheme::drawBookCoverJacketFallback(renderer, displayBook, jX, jY, jW, jH, pct, cornerRadius);
}

void formatCompactSleepStats(const BookReadingStats& bookStats, const uint16_t streakDays, char* buf,
                             const size_t len) {
  if (bookStats.totalReadingSeconds >= 3600) {
    snprintf(buf, len, "%uh %um · %up · %ud streak", static_cast<unsigned>(bookStats.totalReadingSeconds / 3600),
             static_cast<unsigned>((bookStats.totalReadingSeconds % 3600) / 60),
             static_cast<unsigned>(bookStats.totalPagesTurned), static_cast<unsigned>(streakDays));
  } else {
    snprintf(buf, len, "%um · %up · %ud streak", static_cast<unsigned>(bookStats.totalReadingSeconds / 60),
             static_cast<unsigned>(bookStats.totalPagesTurned), static_cast<unsigned>(streakDays));
  }
}

void drawSleepMiniBattery(const GfxRenderer& renderer, int rightX, int centerY, bool black = true);

void formatSleepDateLine(char* buf, size_t len, uint16_t& yearOut, uint8_t& monthOut, uint8_t& dayOut) {
  static constexpr const char* kFullMonths[12] = {"January", "February", "March",     "April",   "May",      "June",
                                                  "July",    "August",   "September", "October", "November", "December"};
  static constexpr const char* kWeekdays[7] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                               "Thursday", "Friday", "Saturday"};
  uint16_t y = 2026;
  uint8_t m = 12, d = 3;
  const bool hasRtc = getLocalRtcDate(y, m, d);
  yearOut = y;
  monthOut = m;
  dayOut = d;
  if (!hasRtc) {
    snprintf(buf, len, "READING MODE");
    return;
  }
  // Sakamoto weekday (0=Sun..6=Sat)
  static constexpr int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  int yy = static_cast<int>(y) - (m < 3 ? 1 : 0);
  const int wd = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + d) % 7;
  snprintf(buf, len, "%s, %s %u, %u", kWeekdays[wd], kFullMonths[m - 1], static_cast<unsigned>(d),
           static_cast<unsigned>(y));
}

bool isSupportedPhotoFile(std::string_view name) {
  return FsHelpers::hasBmpExtension(name) || FsHelpers::hasJpgExtension(name) || FsHelpers::hasPngExtension(name);
}

bool resolvePhotoAlbumDirectory(std::string& outDir) {
  outDir.clear();
  static constexpr const char* kCandidates[] = {"/photo album", "/photo_album", "/photoalbum", "/photos", "/album"};
  char resolved[96];
  for (const char* cand : kCandidates) {
    if (FsHelpers::resolveRootDirectoryIgnoreCase(cand, resolved, sizeof(resolved))) {
      FsFile dir;
      if (Storage.openFileForRead("SLP", resolved, dir)) {
        const bool isDir = dir.isDirectory();
        dir.close();
        if (isDir) {
          outDir = resolved;
          return true;
        }
      }
    }
  }
  return false;
}

void collectImageFilesFromDir(const std::string& dirPath, std::vector<std::string>& outFiles, size_t maxCount = 64) {
  if (dirPath.empty()) return;
  FsFile dir;
  if (!Storage.openFileForRead("SLP", dirPath, dir)) return;
  if (!dir.isDirectory()) {
    dir.close();
    return;
  }
  dir.rewindDirectory();
  char name[256];
  for (FsFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (!entry.isDirectory()) {
      entry.getName(name, sizeof(name));
      std::string_view sv(name);
      if (!sv.empty() && sv[0] != '.' && isSupportedPhotoFile(sv)) {
        std::string full = dirPath;
        if (full.back() != '/') full.push_back('/');
        full.append(sv.data(), sv.size());
        outFiles.push_back(std::move(full));
      }
    }
    entry.close();
    if (outFiles.size() >= maxCount) break;
  }
  dir.close();
  std::sort(outFiles.begin(), outFiles.end());
}

size_t advanceSleepCycleIndex(const char* counterPath, size_t count, size_t step = 1) {
  if (count == 0) return 0;
  size_t idx = 0;
  {
    FsFile f;
    if (Storage.openFileForRead("SLP", counterPath, f)) {
      char buf[16] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) idx = static_cast<size_t>(std::atoi(buf)) % count;
    }
  }
  const size_t nextIdx = (idx + step) % count;
  Storage.mkdir("/.crosspoint");
  {
    FsFile f;
    if (Storage.openFileForWrite("SLP", counterPath, f)) {
      char buf[16];
      const int n = snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(nextIdx));
      if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
      f.close();
    }
  }
  return idx;
}

uint32_t fnv1aHash(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

std::string resolveRenderableBmpForPhoto(const std::string& photoPath, int targetW, int targetH) {
  if (photoPath.empty()) return {};
  if (FsHelpers::hasBmpExtension(photoPath)) return photoPath;
  if (!FsHelpers::hasJpgExtension(photoPath) && !FsHelpers::hasPngExtension(photoPath)) return {};

  Storage.mkdir("/.crosspoint");
  Storage.mkdir("/.crosspoint/album_cache");
  char cachePath[96];
  snprintf(cachePath, sizeof(cachePath), "/.crosspoint/album_cache/%08lx_%dx%d.bmp",
           static_cast<unsigned long>(fnv1aHash(photoPath)), targetW, targetH);
  if (Storage.exists(cachePath)) {
    return std::string(cachePath);
  }

  FsFile inFile;
  if (!Storage.openFileForRead("SLP", photoPath, inFile)) return {};
  FsFile outFile;
  if (!Storage.openFileForWrite("SLP", cachePath, outFile)) {
    inFile.close();
    return {};
  }
  bool ok = false;
  if (FsHelpers::hasJpgExtension(photoPath)) {
    ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(inFile, outFile, targetW, targetH, false);
  } else if (FsHelpers::hasPngExtension(photoPath)) {
    ok = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(inFile, outFile, targetW, targetH, false);
  }
  outFile.close();
  inFile.close();
  if (!ok) {
    Storage.remove(cachePath);
    return {};
  }
  return std::string(cachePath);
}

bool drawCroppedBmpIntoRect(const GfxRenderer& renderer, const std::string& bmpPath, int x, int y, int w, int h) {
  if (bmpPath.empty() || w <= 0 || h <= 0) return false;
  FsFile file;
  if (!Storage.openFileForRead("SLP", bmpPath, file)) return false;
  Bitmap bitmap(file, true);
  bool ok = false;
  if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
    if (bitmap.getWidth() < w || bitmap.getHeight() < h) {
      // Smaller BMP than photo window: keep crisp LightGray photo mat and dead-center the image!
      renderer.fillRectDither(x, y, w, h, Color::LightGray);
      ok = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, x + 4, y + 4, std::max(1, w - 8), std::max(1, h - 8),
                                              true, 0, false);
    } else {
      const float srcRatio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      const float dstRatio = static_cast<float>(w) / static_cast<float>(h);
      float cropX = 0.0f;
      float cropY = 0.0f;
      if (srcRatio > dstRatio) {
        cropX = std::max(0.0f, 1.0f - (dstRatio / srcRatio));
      } else if (srcRatio < dstRatio) {
        cropY = std::max(0.0f, 1.0f - (srcRatio / dstRatio));
      }
      renderer.fillRect(x, y, w, h, false);
      ok = BaseTheme::drawBitmapBwDithered(renderer, bitmap, x, y, w, h, cropX, cropY);
    }
  }
  file.close();
  return ok;
}

void drawComicSpeechBubble(const GfxRenderer& renderer, int x, int y, int w, int h, int tailBaseX, int tailTipX,
                           int tailTipY, const char* text, int fontId = SMALL_FONT_ID) {
  renderer.fillRoundedRect(x + 2, y + 2, w, h, 10, Color::Black);
  renderer.fillRoundedRect(x, y, w, h, 10, Color::White);
  renderer.drawRoundedRect(x, y, w, h, 2, 10, true);
  // Crisp comic speech tail pointing toward the character
  const int bY = (tailTipY >= y + h) ? (y + h - 1) : (y + 1);
  const int tx[3] = {tailBaseX - 7, tailBaseX + 7, tailTipX};
  const int ty[3] = {bY, bY, tailTipY};
  renderer.fillPolygon(tx, ty, 3, false);
  renderer.drawLine(tx[0], ty[0], tx[2], ty[2], true);
  renderer.drawLine(tx[1], ty[1], tx[2], ty[2], true);
  if (text && text[0] != '\0') {
    const std::string vis = renderer.truncatedText(fontId, text, std::max(24, w - 16), EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(fontId, vis.c_str(), EpdFontFamily::BOLD);
    const int lh = renderer.getLineHeight(fontId);
    renderer.drawText(fontId, x + (w - tw) / 2, y + (h - lh) / 2, vis.c_str(), true, EpdFontFamily::BOLD);
  }
}

void drawSleepProgressBar(const GfxRenderer& renderer, int x, int barY, int width, float pct, int barH = 10) {
  char pctBuf[12];
  snprintf(pctBuf, sizeof(pctBuf), "%.0f%%", pct);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
  const int barW = std::max(72, width - pw - 10);
  const int r = barH / 2;
  renderer.drawRoundedRect(x, barY + 3, barW, barH, 1, r, true);
  const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(barW - 4));
  if (fillW > 0) renderer.fillRoundedRect(x + 2, barY + 5, fillW, barH - 4, std::max(1, r - 2), Color::Black);
  renderer.drawText(SMALL_FONT_ID, x + width - pw, barY, pctBuf, true, EpdFontFamily::BOLD);
}

enum class SleepStatsStyle : uint8_t {
  Capsule,       // RoundedRaff / Dino: bubbly rounded LightGray pills
  Comic,         // Spidey / Sleep Spidey: sharp comic panels with offset solid black shadow
  Retro8Bit,     // Mario / Retro Stage: double-bordered 8-bit square HUD blocks
  TcgCard,       // TCG Card / Pikachu: collector framed boxes with dark top cap strip
  IpodLcd,       // iPod Classic: single segmented LCD bar with hairline dividers
  BookFolio,     // Bookshelf: literary double-bordered bookplate boxes
  CalendarGrid,  // Calendar: crisp planner cells with header rule
  Minimal,       // Dashboard / Minimal / Lyra / Classic: sleek rounded modern boxes
};

SleepStatsStyle sleepStatsStyleForTheme(CrossPointSettings::UI_THEME theme) {
  switch (theme) {
    case CrossPointSettings::UI_THEME::ROUNDEDRAFF: return SleepStatsStyle::Capsule;
    case CrossPointSettings::UI_THEME::ZEN:         return SleepStatsStyle::Comic;
    case CrossPointSettings::UI_THEME::MARIO:       return SleepStatsStyle::Retro8Bit;
    case CrossPointSettings::UI_THEME::PIKACHU:     return SleepStatsStyle::TcgCard;
    case CrossPointSettings::UI_THEME::IPOD:        return SleepStatsStyle::IpodLcd;
    case CrossPointSettings::UI_THEME::BOOK:        return SleepStatsStyle::BookFolio;
    default:                                        return SleepStatsStyle::Minimal;
  }
}

void drawSleepStatsPills(const GfxRenderer& renderer, int x, int stripY, int width, int stripH,
                         const BookReadingStats& bookStats, uint16_t streakDays,
                         SleepStatsStyle style = SleepStatsStyle::Capsule) {
  const int pillGap = (style == SleepStatsStyle::IpodLcd) ? 0 : 10;
  const int statW = (width - pillGap * 2) / 3;
  char timeVal[20], pagesVal[16], streakVal[16];
  if (bookStats.totalReadingSeconds >= 3600) {
    snprintf(timeVal, sizeof(timeVal), "%uh %um", static_cast<unsigned>(bookStats.totalReadingSeconds / 3600),
             static_cast<unsigned>((bookStats.totalReadingSeconds % 3600) / 60));
  } else {
    snprintf(timeVal, sizeof(timeVal), "%u min", static_cast<unsigned>(bookStats.totalReadingSeconds / 60));
  }
  snprintf(pagesVal, sizeof(pagesVal), "%u", static_cast<unsigned>(bookStats.totalPagesTurned));
  snprintf(streakVal, sizeof(streakVal), "%ud", static_cast<unsigned>(streakDays));
  const char* sLabels[3] = {"TIME", "PAGES", "STREAK"};
  const char* sVals[3] = {timeVal, pagesVal, streakVal};

  if (style == SleepStatsStyle::IpodLcd) {
    renderer.fillRoundedRect(x, stripY, width, stripH, 4, Color::White);
    renderer.fillRectDither(x + 1, stripY + stripH - 22, width - 2, 21, Color::LightGray);
    renderer.drawRoundedRect(x, stripY, width, stripH, 1, 4, true);
    renderer.drawLine(x + statW, stripY + 2, x + statW, stripY + stripH - 2, true);
    renderer.drawLine(x + statW * 2, stripY + 2, x + statW * 2, stripY + stripH - 2, true);
  }

  for (int i = 0; i < 3; ++i) {
    const int sx = x + i * (statW + pillGap);
    switch (style) {
      case SleepStatsStyle::Comic:
        renderer.fillRect(sx + 3, stripY + 3, statW, stripH, true);
        renderer.fillRect(sx, stripY, statW, stripH, false);
        renderer.drawRect(sx, stripY, statW, stripH, true);
        renderer.drawRect(sx + 1, stripY + 1, statW - 2, stripH - 2, true);
        break;
      case SleepStatsStyle::Retro8Bit:
        renderer.fillRect(sx, stripY, statW, stripH, false);
        renderer.drawRect(sx, stripY, statW, stripH, true);
        renderer.drawRect(sx + 3, stripY + 3, statW - 6, stripH - 6, true);
        break;
      case SleepStatsStyle::TcgCard:
        renderer.fillRoundedRect(sx, stripY, statW, stripH, 4, Color::White);
        renderer.fillRectDither(sx + 1, stripY + 1, statW - 2, 24, Color::LightGray);
        renderer.drawRoundedRect(sx, stripY, statW, stripH, 2, 4, true);
        renderer.drawLine(sx + 2, stripY + 25, sx + statW - 2, stripY + 25, true);
        break;
      case SleepStatsStyle::BookFolio:
        renderer.fillRoundedRect(sx, stripY, statW, stripH, 3, Color::White);
        renderer.drawRoundedRect(sx, stripY, statW, stripH, 1, 3, true);
        renderer.drawLine(sx + 8, stripY + stripH - 23, sx + statW - 8, stripY + stripH - 23, true);
        break;
      case SleepStatsStyle::CalendarGrid:
        renderer.fillRoundedRect(sx, stripY, statW, stripH, 6, Color::White);
        renderer.fillRectDither(sx + 1, stripY + stripH - 21, statW - 2, 20, Color::LightGray);
        renderer.drawRoundedRect(sx, stripY, statW, stripH, 1, 6, true);
        renderer.drawLine(sx + 1, stripY + stripH - 21, sx + statW - 1, stripY + stripH - 21, true);
        break;
      case SleepStatsStyle::IpodLcd:
        break;
      case SleepStatsStyle::Minimal:
        renderer.fillRoundedRect(sx, stripY, statW, stripH, 7, Color::White);
        renderer.drawRoundedRect(sx, stripY, statW, stripH, 1, 7, true);
        break;
      case SleepStatsStyle::Capsule:
      default:
        renderer.fillRoundedRect(sx, stripY, statW, stripH, 14, Color::LightGray);
        renderer.drawRoundedRect(sx, stripY, statW, stripH, 1, 14, true);
        break;
    }
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, sVals[i], EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, sx + (statW - vw) / 2, stripY + 5, sVals[i], true, EpdFontFamily::BOLD);
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, sLabels[i]);
    renderer.drawText(SMALL_FONT_ID, sx + (statW - lw) / 2, stripY + stripH - 20, sLabels[i], true);
  }
}

void drawSpideyStyleReadingCard(const GfxRenderer& renderer, const std::string& path, int cardX, int cardY, int cardW,
                                int cardH, SleepStatsStyle statsStyle = SleepStatsStyle::Capsule) {
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, 14, Color::White);
  renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, 14, true);

  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;

  if (!path.empty()) {
    const RecentBook book = recentBookForPath(path);
    const BookReadingStats bookStats = loadBookStatsForPath(path);
    const float rawPct = RecentBookProgress::loadPercent(book);
    const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

    const int covH = 158;
    const int covW = 106;
    const int covX = cardX + 16;
    const int covY = cardY + 18;
    drawSleepBookCoverOrJacket(renderer, book, path, pct, covX, covY, covW, covH, true, 5);

    const int ix = covX + covW + 16;
    const int iw = (cardX + cardW - 16) - ix;
    int iy = covY + 2;
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

    renderer.drawText(SMALL_FONT_ID, ix, iy, "CURRENTLY READING", true, EpdFontFamily::BOLD);
    iy += smallLH + 6;

    const int barY = covY + covH - 20;
    const int titleFont = BaseTheme::bookTitleFontFor(BITTER_14_FONT_ID, book.title.c_str());
    const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
    const int effTitleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, book.title.c_str());
    iy += titlePad;
    const auto tLines = renderer.wrappedText(titleFont, book.title.c_str(), iw, 3, EpdFontFamily::BOLD);
    for (const auto& l : tLines) {
      if (iy + effTitleLH > barY - 10) break;
      renderer.drawText(titleFont, ix, iy, l.c_str(), true, EpdFontFamily::BOLD);
      iy += effTitleLH + 3;
    }

    const int authPad = BaseTheme::cjkTopPad(renderer, UI_10_FONT_ID, book.author.c_str());
    const int effAuthLH = BaseTheme::effectiveTextLineHeight(renderer, UI_10_FONT_ID, book.author.c_str());
    if (!book.author.empty() && iy + authPad + effAuthLH + 4 <= barY - 8) {
      const auto aVis = renderer.truncatedText(UI_10_FONT_ID, book.author.c_str(), iw, EpdFontFamily::ITALIC);
      renderer.drawText(UI_10_FONT_ID, ix, iy + 4 + authPad, aVis.c_str(), true, EpdFontFamily::ITALIC);
    }

    drawSleepProgressBar(renderer, ix, barY, iw, pct, 10);
    drawSleepStatsPills(renderer, cardX + 16, cardY + cardH - 66, cardW - 32, 50, bookStats, streakDays, statsStyle);
  } else {
    const char* ready = "Ready for your next read";
    const int rw = renderer.getTextWidth(BITTER_14_FONT_ID, ready, EpdFontFamily::BOLD);
    renderer.drawText(BITTER_14_FONT_ID, cardX + (cardW - rw) / 2, cardY + cardH / 2 - 22, ready, true,
                      EpdFontFamily::BOLD);
    char streakBuf[48];
    snprintf(streakBuf, sizeof(streakBuf), "READING STREAK: %u DAYS", static_cast<unsigned>(streakDays));
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, streakBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + (cardW - sw) / 2, cardY + cardH / 2 + 12, streakBuf, true,
                      EpdFontFamily::BOLD);
  }
}
}  // namespace

void SleepActivity::renderCalendarSleepScreen() const {
  static const char* const kFullMonths[12] = {"January", "February", "March",     "April",   "May",      "June",
                                              "July",    "August",   "September", "October", "November", "December"};
  static const char* const kShortWeekdays[7] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
  static const char* const kMotivationQuotes[] = {
      "Small steps every day build a life you are proud of.",
      "You are stronger than every storm you have walked through.",
      "Keep going. Every page turned brings new clarity.",
      "Breathe deeply; calm minds carry the heaviest loads.",
      "Begin where you are, use what you have, do what you can.",
      "Even slow progress is still forward motion.",
      "Your quiet consistency will outlast every doubt.",
      "Rest when weary, then rise steady and unafraid.",
      "Today is a fresh chapter—write it with courage.",
      "Gentle patience turns hard seasons into strength.",
      "A calm heart sees the path through any fog.",
      "Trust the pace of your own growth.",
      "Hard roads often lead to the clearest views.",
      "Focus on what is right in front of you; you can handle this.",
      "Kindness to yourself is fuel for the journey ahead.",
      "Every sunrise is quiet proof you get to begin again.",
      "Stay curious, stay humble, stay relentless.",
      "Peace comes when you focus on what you can shape today.",
      "One honest hour of effort beats a week of worry.",
      "Let your discipline speak louder than your doubts.",
  };

  const auto isLeapYear = [](const uint16_t y) -> bool { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); };
  const auto daysInMonth = [&](const uint16_t y, const uint8_t m) -> uint8_t {
    static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 30;
    return (m == 2 && isLeapYear(y)) ? 29 : kDays[m - 1];
  };
  // Sakamoto's algorithm: 0 = Sunday .. 6 = Saturday
  const auto weekdayOf = [](uint16_t y, const uint8_t m, const uint8_t d) -> uint8_t {
    static const uint8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y--;
    return static_cast<uint8_t>((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
  };

  uint16_t year = 0;
  uint8_t month = 0;
  uint8_t day = 0;
  if (!getLocalRtcDate(year, month, day)) {
    // Fallback cleanly if RTC has never been synced.
    return renderDefaultSleepScreen();
  }

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  int insetTop = 0, insetRight = 0, insetBottom = 0, insetLeft = 0;
  renderer.getOrientedViewableTRBL(&insetTop, &insetRight, &insetBottom, &insetLeft);

  const int padX = std::max(24, screenW / 18);
  const int left = insetLeft + padX;
  const int right = screenW - insetRight - padX;
  const int contentW = std::max(1, right - left);
  const int top = insetTop + std::max(28, screenH / 24);
  const int bottom = screenH - insetBottom - std::max(20, screenH / 32);

  renderer.clearScreen();
  drawSleepMatteFrame(renderer, true);

  // --- Editorial Header: Month + Year & random motivational life quote on left, bold Day badge on right ---
  char monthYearBuf[32];
  snprintf(monthYearBuf, sizeof(monthYearBuf), "%s %u", kFullMonths[month - 1], static_cast<unsigned>(year));
  char dayBadgeBuf[8];
  snprintf(dayBadgeBuf, sizeof(dayBadgeBuf), "%u", static_cast<unsigned>(day));

  const int badgeSize = 58;
  const int badgeX = right - badgeSize;
  const int badgeY = top + 2;
  renderer.fillRoundedRect(badgeX, badgeY, badgeSize, badgeSize, 12, Color::Black);
  const int badgeTextW = renderer.getTextWidth(BITTER_16_FONT_ID, dayBadgeBuf, EpdFontFamily::BOLD);
  const int badgeTextH = renderer.getLineHeight(BITTER_16_FONT_ID);
  renderer.drawText(BITTER_16_FONT_ID, badgeX + (badgeSize - badgeTextW) / 2,
                    badgeY + (badgeSize - badgeTextH) / 2 + 1, dayBadgeBuf, false, EpdFontFamily::BOLD);

  const int titleMaxW = std::max(40, badgeX - left - 14);
  const std::string visibleMonthYear =
      renderer.truncatedText(BITTER_16_FONT_ID, monthYearBuf, titleMaxW, EpdFontFamily::BOLD);
  renderer.drawText(BITTER_16_FONT_ID, left, top, visibleMonthYear.c_str(), true, EpdFontFamily::BOLD);

  // Deterministic one quote per day (zero extra wake/sleep overhead; refreshes cleanly each morning).
  constexpr size_t kQuoteCount = sizeof(kMotivationQuotes) / sizeof(kMotivationQuotes[0]);
  const size_t quoteIdx =
      (static_cast<size_t>(year) * 372u + static_cast<size_t>(month) * 31u + static_cast<size_t>(day)) % kQuoteCount;
  const int quoteY = top + renderer.getLineHeight(BITTER_16_FONT_ID) + 6;
  const int quoteLH = renderer.getLineHeight(SMALL_FONT_ID);
  const auto quoteLines = renderer.wrappedText(SMALL_FONT_ID, kMotivationQuotes[quoteIdx], titleMaxW, 2);
  int quoteEndY = quoteY;
  for (const auto& qLine : quoteLines) {
    renderer.drawText(SMALL_FONT_ID, left, quoteEndY, qLine.c_str(), true);
    quoteEndY += quoteLH + 1;
  }

  const int headerBottomY = std::max(badgeY + badgeSize, quoteEndY) + 14;
  renderer.fillRect(left, headerBottomY, contentW, 2, true);

  // --- Clean full-page Calendar + Sleeping Pikachu Month-Day Progress + Calendar Stats ---
  const int footerFontH = renderer.getLineHeight(SMALL_FONT_ID);
  const int footerTopY = bottom - footerFontH - 12;
  const int pikaBandH = 128;
  const int pikaBandTop = footerTopY - pikaBandH;
  renderer.fillRect(left, footerTopY, contentW, 1, true);

  // --- 7-column Monthly Calendar Grid (Monday first) ---
  const int colW = contentW / 7;
  const int gridLeft = left + (contentW - colW * 7) / 2;
  const int weekdayHeaderY = headerBottomY + 18;
  const int weekdayHeaderH = renderer.getLineHeight(SMALL_FONT_ID);

  for (int col = 0; col < 7; ++col) {
    const int w = renderer.getTextWidth(SMALL_FONT_ID, kShortWeekdays[col]);
    const int cx = gridLeft + col * colW + (colW - w) / 2;
    renderer.drawText(SMALL_FONT_ID, cx, weekdayHeaderY, kShortWeekdays[col], true);
  }

  const int gridRuleY = weekdayHeaderY + weekdayHeaderH + 10;
  renderer.fillRect(left, gridRuleY, contentW, 1, true);

  const uint8_t firstDowMon = static_cast<uint8_t>((weekdayOf(year, month, 1) + 6) % 7);
  const uint8_t totalDays = daysInMonth(year, month);
  const int numRows = (static_cast<int>(firstDowMon) + static_cast<int>(totalDays) + 6) / 7;
  const int effectiveRows = std::max(5, std::min(6, numRows));

  const int gridBodyTop = gridRuleY + 10;
  const int gridBodyBottom = pikaBandTop - 8;
  const int rowH = std::max(38, (gridBodyBottom - gridBodyTop) / effectiveRows);
  const int dayFontH = renderer.getLineHeight(UI_12_FONT_ID);
  const int pillW = std::min(colW - 6, 48);
  const int pillH = std::min(rowH - 8, 46);

  for (uint8_t d = 1; d <= totalDays; ++d) {
    const int slot = static_cast<int>(firstDowMon) + static_cast<int>(d) - 1;
    const int row = slot / 7;
    const int col = slot % 7;
    const int cellX = gridLeft + col * colW;
    const int cellY = gridBodyTop + row * rowH;

    char numBuf[4];
    snprintf(numBuf, sizeof(numBuf), "%u", static_cast<unsigned>(d));
    const bool isToday = (d == day);
    const auto style = isToday ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int textW = renderer.getTextWidth(UI_12_FONT_ID, numBuf, style);
    const int textX = cellX + (colW - textW) / 2;
    const int textY = cellY + (rowH - dayFontH) / 2;

    if (isToday) {
      const int px = cellX + (colW - pillW) / 2;
      const int py = cellY + (rowH - pillH) / 2;
      renderer.fillRoundedRect(px, py, pillW, pillH, 10, Color::Black);
      renderer.drawText(UI_12_FONT_ID, textX, textY, numBuf, false, style);
    } else {
      renderer.drawText(UI_12_FONT_ID, textX, textY, numBuf, true, style);
    }
  }

  // Sleeping Pikachu resting right on the Month-Day Progress Bar at today's calendar day % + Calendar stats!
  const float monthPct =
      totalDays > 1 ? (static_cast<float>(day - 1) * 100.0f / static_cast<float>(totalDays - 1)) : 100.0f;
  const int trackY = pikaBandTop + 44;
  const int trackX = left + 4;
  const int trackW = contentW - 8;
  const int pikaW = CustomPhotoArt::kSleepingPikaArtWidth;
  const int pikaH = CustomPhotoArt::kSleepingPikaArtHeight;
  const int pikaX = trackX + static_cast<int>((monthPct / 100.0f) * static_cast<float>(std::max(1, trackW - pikaW)));
  const int pikaY = trackY - pikaH + 3;
  // Crisp Pokéball-capped month progress bar
  renderer.drawRoundedRect(trackX, trackY, trackW, 10, 1, 5, true);
  const int fillW = static_cast<int>((monthPct / 100.0f) * static_cast<float>(trackW - 4));
  if (fillW > 0) renderer.fillRoundedRect(trackX + 2, trackY + 2, fillW, 6, 3, Color::Black);
  BaseTheme::drawMonoImage(renderer, pikaX, pikaY, pikaW, pikaH, CustomPhotoArt::kSleepingPikaArt, true);
  // Crisp Calendar Month-Day stats cells below the progress track (Day / Left / Month %)
  const int statsY = trackY + 18;
  const int statsH = std::max(44, footerTopY - statsY - 8);
  const int gap = 10;
  const int cellW = (contentW - gap * 2) / 3;
  char vDay[16], vLeft[16], vPct[16];
  snprintf(vDay, sizeof(vDay), "%u / %u", static_cast<unsigned>(day), static_cast<unsigned>(totalDays));
  snprintf(vLeft, sizeof(vLeft), "%u d", static_cast<unsigned>(totalDays - day));
  snprintf(vPct, sizeof(vPct), "%.0f%%", monthPct);
  const char* cVals[3] = {vDay, vLeft, vPct};
  const char* cLbls[3] = {"DAY", "LEFT", "MONTH"};
  for (int i = 0; i < 3; ++i) {
    const int sx = left + i * (cellW + gap);
    renderer.fillRoundedRect(sx, statsY, cellW, statsH, 6, Color::White);
    renderer.fillRectDither(sx + 1, statsY + statsH - 19, cellW - 2, 18, Color::LightGray);
    renderer.drawRoundedRect(sx, statsY, cellW, statsH, 1, 6, true);
    renderer.drawLine(sx + 1, statsY + statsH - 19, sx + cellW - 1, statsY + statsH - 19, true);
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, cVals[i], EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, sx + (cellW - vw) / 2, statsY + 4, cVals[i], true, EpdFontFamily::BOLD);
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, cLbls[i]);
    renderer.drawText(SMALL_FONT_ID, sx + (cellW - lw) / 2, statsY + statsH - 18, cLbls[i], true);
  }

  // Minimal footer: customizable Status Name on left + battery percentage on right
  const int footerTextY = footerTopY + 10;
  char battBuf[16];
  snprintf(battBuf, sizeof(battBuf), "%u%%", static_cast<unsigned>(powerManager.getBatteryPercentage()));
  const int battW = renderer.getTextWidth(SMALL_FONT_ID, battBuf);
  renderer.drawText(SMALL_FONT_ID, right - battW, footerTextY, battBuf, true);
  if (SETTINGS.statusBarName[0] != '\0') {
    const std::string owner =
        renderer.truncatedText(SMALL_FONT_ID, SETTINGS.statusBarName, std::max(24, contentW - battW - 14),
                               EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, left, footerTextY, owner.c_str(), true, EpdFontFamily::BOLD);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }

  // Daily-only full/half refresh policy:
  // First sleep on a new local calendar day performs a clean HALF_REFRESH and records
  // the date; subsequent sleeps on the same day use a single FAST_REFRESH without
  // full-flash cycling or overnight RTC timer wakeups.
  const uint32_t todayYmd =
      static_cast<uint32_t>(year) * 10000U + static_cast<uint32_t>(month) * 100U + static_cast<uint32_t>(day);
  const bool isNewDay = (todayYmd != APP_STATE.lastCalendarSleepYmd);
  if (isNewDay) {
    APP_STATE.lastCalendarSleepYmd = todayYmd;
    APP_STATE.saveToFile();
  }
  LOG_INF("SLP", "Calendar sleep (%04u-%02u-%02u, %s)", static_cast<unsigned>(year), static_cast<unsigned>(month),
          static_cast<unsigned>(day), isNewDay ? "new day: HALF_REFRESH" : "same day: FAST_REFRESH");
  renderer.displayBuffer(isNewDay ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH,
                         TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

namespace {
void drawViewfinderTicks(const GfxRenderer& renderer, int x, int y, int w, int h, int tickLen) {
  const int gap = 7;
  const int x0 = x - gap;
  const int y0 = y - gap;
  const int x1 = x + w + gap;
  const int y1 = y + h + gap;
  // Top-left
  renderer.fillRect(x0, y0, tickLen, 2, true);
  renderer.fillRect(x0, y0, 2, tickLen, true);
  // Top-right
  renderer.fillRect(x1 - tickLen, y0, tickLen, 2, true);
  renderer.fillRect(x1 - 2, y0, 2, tickLen, true);
  // Bottom-left
  renderer.fillRect(x0, y1 - 2, tickLen, 2, true);
  renderer.fillRect(x0, y1 - tickLen, 2, tickLen, true);
  // Bottom-right
  renderer.fillRect(x1 - tickLen, y1 - 2, tickLen, 2, true);
  renderer.fillRect(x1 - 2, y1 - tickLen, 2, tickLen, true);
}
void drawSleepMiniBattery(const GfxRenderer& renderer, int rightX, int centerY, bool black) {
  const int pct = std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100);
  char bBuf[8];
  snprintf(bBuf, sizeof(bBuf), "%d%%", pct);
  const int bw = renderer.getTextWidth(SMALL_FONT_ID, bBuf, EpdFontFamily::BOLD);
  const int bh = renderer.getLineHeight(SMALL_FONT_ID);
  const int iconW = 22;
  const int iconH = 11;
  const int iconX = rightX - iconW - 2;
  const int iconY = centerY - iconH / 2;
  renderer.drawRect(iconX, iconY, iconW, iconH, black);
  renderer.fillRect(iconX + iconW, iconY + 3, 2, 5, black);
  const int fillW = ((iconW - 4) * pct) / 100;
  if (fillW > 0) renderer.fillRect(iconX + 2, iconY + 2, fillW, iconH - 4, black);
  renderer.drawText(SMALL_FONT_ID, iconX - bw - 6, centerY - bh / 2, bBuf, black, EpdFontFamily::BOLD);
}

void drawFastClickWheel(const GfxRenderer& renderer, int cx, int cy, int rOuter, int rInner) {
  // Pure integer scanline ring fill + midpoint borders (zero float cos/sin -> ~20x faster on ESP32-C3!)
  const int rOutSq = rOuter * rOuter;
  const int rInSq = rInner * rInner;
  const int rOutInnerSq = (rOuter - 2) * (rOuter - 2);
  const int rInOuterSq = (rInner + 2) * (rInner + 2);
  for (int dy = -rOuter; dy <= rOuter; ++dy) {
    const int dy2 = dy * dy;
    const int remOut = rOutSq - dy2;
    if (remOut < 0) continue;
    int xOut = static_cast<int>(std::sqrt(static_cast<float>(remOut)));
    const int py = cy + dy;
    for (int dx = -xOut; dx <= xOut; ++dx) {
      const int d2 = dx * dx + dy2;
      if (d2 < rInSq) continue;
      if (d2 >= rOutInnerSq || d2 <= rInOuterSq) {
        renderer.drawPixel(cx + dx, py, true);
      } else if (((dx + dy) & 1) == 0) {
        renderer.drawPixel(cx + dx, py, true);
      }
    }
  }
}

std::string deriveQrAutoHeading(const std::string& payload) {
  if (payload.rfind("WIFI:", 0) == 0) return "Wi-Fi Access";
  if (payload.rfind("BEGIN:VCARD", 0) == 0 || payload.rfind("MECARD:", 0) == 0) return "Contact Card";
  if (payload.rfind("mailto:", 0) == 0) return "Email Contact";
  if (payload.rfind("tel:", 0) == 0) return "Phone Contact";
  if (payload.rfind("https://", 0) == 0 || payload.rfind("http://", 0) == 0) return "Scan to Visit";
  return "Scan to Connect";
}
}  // namespace

void SleepActivity::renderQrSleepScreen() const {
  // Distinctive Digital Card / QR Sleep Screen (kept completely distinct from book/reading sleep screens):
  // Owner badge + Date + Battery header, Smart QR Heading, crisp Viewfinder QR Card & If-Found Footer.
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  // Sleek outer matte double frame
  const int pad = 22;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 14, true);

  // Top Header Strip: Owner Name (left) | Battery + Mini Icon (right)
  const int innerX = pad + 22;
  const int innerW = frameW - 44;
  const int hdrY = pad + 20;
  const int hdrH = 26;
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "DIGITAL CARD";
  const std::string ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, innerW - 92, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, innerX, hdrY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, ownerVis.c_str(),
                    true, EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, innerX + innerW, hdrY + hdrH / 2, true);
  renderer.drawLine(innerX, hdrY + hdrH + 10, innerX + innerW, hdrY + hdrH + 10, true);

  // Clean local date right below the top bar (useful everyday glance info, no book clutter!)
  uint16_t year = 0;
  uint8_t month = 0, day = 0;
  int titleTopY = hdrY + hdrH + 26;
  if (getLocalRtcDate(year, month, day)) {
    char dateBuf[48];
    formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
    const int dw = renderer.getTextWidth(SMALL_FONT_ID, dateBuf);
    renderer.drawText(SMALL_FONT_ID, (screenW - dw) / 2, titleTopY, dateBuf, true);
    titleTopY += renderer.getLineHeight(SMALL_FONT_ID) + 18;
  } else {
    titleTopY += 14;
  }

  std::string qrTitle;
  std::string qrPayload;
  const bool hasQr = loadLockScreenQrPayload(qrTitle, qrPayload);

  const int cardSize = std::min(312, screenW - 112);
  const int cardX = (screenW - cardSize) / 2;
  const int cardY = std::max(titleTopY + 54, (screenH - cardSize) / 2 - 12);

  if (hasQr) {
    // Smart heading above the QR code (custom "Label | ..." or auto-detected card type)
    const std::string heading = qrTitle.empty() ? deriveQrAutoHeading(qrPayload) : qrTitle;
    const auto headVis = renderer.truncatedText(BITTER_16_FONT_ID, heading.c_str(), innerW, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(BITTER_16_FONT_ID, headVis.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(BITTER_16_FONT_ID, (screenW - tw) / 2, titleTopY, headVis.c_str(), true, EpdFontFamily::BOLD);

    drawViewfinderTicks(renderer, cardX, cardY, cardSize, cardSize, 16);

    // Clean "SCAN WITH CAMERA" capsule pill below QR (no raw /qr.txt payload text below!)
    const char* hint = "SCAN WITH CAMERA";
    const int hw = renderer.getTextWidth(SMALL_FONT_ID, hint, EpdFontFamily::BOLD);
    const int pillW = hw + 30;
    const int pillH = renderer.getLineHeight(SMALL_FONT_ID) + 12;
    const int pillY = cardY + cardSize + 32;
    renderer.fillRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, pillH / 2, Color::LightGray);
    renderer.drawRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, 1, pillH / 2, true);
    renderer.drawText(SMALL_FONT_ID, (screenW - hw) / 2, pillY + 6, hint, true, EpdFontFamily::BOLD);
  } else {
    const int msgY = screenH / 2 - 42;
    renderer.drawCenteredText(BITTER_14_FONT_ID, msgY, "No QR configured", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, msgY + 34, "Settings > Display > Lock Screen QR Text", true);
    renderer.drawCenteredText(SMALL_FONT_ID, msgY + 58, "Tip: Use \"Label | https://...\" or /qr.txt", true);
  }

  // Bottom utility footer inside frame (If-Found / Quick Connect note)
  const int footRuleY = pad + frameH - 46;
  renderer.drawLine(innerX, footRuleY, innerX + innerW, footRuleY, true);
  const char* footL = "IF FOUND, PLEASE SCAN";
  const char* footR = "X3 E-READER";
  const int footY = footRuleY + 12;
  renderer.drawText(SMALL_FONT_ID, innerX, footY, footL, true, EpdFontFamily::BOLD);
  const int frW = renderer.getTextWidth(SMALL_FONT_ID, footR);
  renderer.drawText(SMALL_FONT_ID, innerX + innerW - frW, footY, footR, true);

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }

  // Always keep QR code crisp dark-on-white so every phone camera scans instantaneously!
  if (hasQr) {
    renderer.fillRoundedRect(cardX, cardY, cardSize, cardSize, 14, Color::White);
    renderer.drawRoundedRect(cardX, cardY, cardSize, cardSize, 2, 14, true);
    const int qPad = 20;
    QrUtils::drawQrCode(renderer, Rect{cardX + qPad, cardY + qPad, cardSize - qPad * 2, cardSize - qPad * 2},
                        qrPayload);
  }

  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderTypographyQuoteSleepScreen() const {
  // Option 3: Minimal Modern Typography Date & Daily Motivational Quote
  static const char* const kDailyQuotes[] = {
      "Small steps every day build a life you are proud of.",
      "Keep going. Every page turned brings new clarity.",
      "Breathe deeply; calm minds carry the heaviest loads.",
      "Begin where you are, use what you have, do what you can.",
      "Your quiet consistency will outlast every doubt.",
      "Today is a fresh chapter - write it with courage.",
      "Gentle patience turns hard seasons into strength.",
      "A calm heart sees the path through any fog.",
      "Trust the pace of your own growth.",
      "Stay curious, stay humble, stay relentless.",
      "Peace comes when you focus on what you can shape today.",
      "One honest hour of effort beats a week of worry.",
  };

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  char dateBuf[48];
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);

  // Clean Swiss-style architectural double frame + Owner/Battery micro-header
  const int pad = 28;
  const int innerX = pad + 22;
  const int innerW = screenW - innerX * 2;
  renderer.drawRoundedRect(pad, pad, screenW - pad * 2, screenH - pad * 2, 2, 20, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, screenW - (pad + 5) * 2, screenH - (pad + 5) * 2, 1, 16, true);

  const int hdrY = pad + 18;
  const int hdrH = 22;
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "DAILY QUOTE";
  const auto ownerVis = renderer.truncatedText(SMALL_FONT_ID, owner, innerW - 92, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, innerX, hdrY + (hdrH - renderer.getLineHeight(SMALL_FONT_ID)) / 2, ownerVis.c_str(),
                    true, EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, innerX + innerW, hdrY + hdrH / 2, true);
  renderer.drawLine(innerX, hdrY + hdrH + 8, innerX + innerW, hdrY + hdrH + 8, true);

  // Top giant centered Day badge + crisp Date string
  char dayNum[8];
  snprintf(dayNum, sizeof(dayNum), "%02u", static_cast<unsigned>(day));
  const int badgeSize = 108;
  const int badgeX = (screenW - badgeSize) / 2;
  const int badgeY = hdrY + hdrH + 44;
  renderer.fillRoundedRect(badgeX, badgeY, badgeSize, badgeSize, 24, Color::LightGray);
  renderer.drawRoundedRect(badgeX, badgeY, badgeSize, badgeSize, 2, 24, true);
  const int dw = renderer.getTextWidth(BITTER_16_FONT_ID, dayNum, EpdFontFamily::BOLD);
  const int dh = renderer.getLineHeight(BITTER_16_FONT_ID);
  renderer.drawText(BITTER_16_FONT_ID, (screenW - dw) / 2, badgeY + (badgeSize - dh) / 2, dayNum, true,
                    EpdFontFamily::BOLD);

  const int dateW = renderer.getTextWidth(UI_12_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, (screenW - dateW) / 2, badgeY + badgeSize + 22, dateBuf, true, EpdFontFamily::BOLD);

  // Thin symmetrical divider
  const int ruleY = badgeY + badgeSize + 68;
  renderer.fillRect((screenW - 84) / 2, ruleY, 84, 3, true);

  // Centerpiece daily motivational quote (deterministic 1 quote per calendar day)
  const size_t qCount = sizeof(kDailyQuotes) / sizeof(kDailyQuotes[0]);
  const size_t qIdx = (static_cast<size_t>(year) * 372u + static_cast<size_t>(month) * 31u + day) % qCount;
  const int qMaxW = innerW - 24;
  const auto qLines = renderer.wrappedText(BITTER_14_FONT_ID, kDailyQuotes[qIdx], qMaxW, 4, EpdFontFamily::ITALIC);
  const int qLH = renderer.getLineHeight(BITTER_14_FONT_ID);
  int qy = ruleY + 52;
  for (const auto& l : qLines) {
    const int lw = renderer.getTextWidth(BITTER_14_FONT_ID, l.c_str(), EpdFontFamily::ITALIC);
    renderer.drawText(BITTER_14_FONT_ID, (screenW - lw) / 2, qy, l.c_str(), true, EpdFontFamily::ITALIC);
    qy += qLH + 6;
  }

  // Refined bottom current-book card (Title + Progress Bar + Reading Time/Streak)
  const std::string path = resolveSleepBookPath(currentBookPath);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
  if (!path.empty()) {
    const RecentBook book = recentBookForPath(path);
    const BookReadingStats bookStats = loadBookStatsForPath(path);
    const float rawPct = RecentBookProgress::loadPercent(book);
    const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;
    const int cardH = 88;
    const int cardY = screenH - pad - cardH - 22;
    renderer.fillRoundedRect(innerX, cardY, innerW, cardH, 12, Color::LightGray);
    renderer.drawRoundedRect(innerX, cardY, innerW, cardH, 1, 12, true);
    const auto visTitle = renderer.truncatedText(UI_10_FONT_ID, book.title.c_str(), innerW - 28, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, visTitle.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, (screenW - tw) / 2, cardY + 12, visTitle.c_str(), true, EpdFontFamily::BOLD);

    const int barX = innerX + 22;
    const int barW = innerW - 44;
    const int barY = cardY + 42;
    renderer.fillRoundedRect(barX, barY, barW, 8, 4, Color::White);
    renderer.drawRoundedRect(barX, barY, barW, 8, 1, 4, true);
    const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(barW - 4));
    if (fillW > 0) renderer.fillRoundedRect(barX + 2, barY + 2, fillW, 4, 2, Color::Black);

    char subBuf[64];
    char statBuf[48];
    formatCompactSleepStats(bookStats, streakDays, statBuf, sizeof(statBuf));
    snprintf(subBuf, sizeof(subBuf), "%.0f%%  ·  %s", pct, statBuf);
    const auto subVis = renderer.truncatedText(SMALL_FONT_ID, subBuf, innerW - 24, EpdFontFamily::BOLD);
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, subVis.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, (screenW - sw) / 2, cardY + 58, subVis.c_str(), true, EpdFontFamily::BOLD);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderIpodPlayerSleepScreen() const {
  // Option 4 & iPod Paired Sleep Screen: Classic iPod "Now Paused" Player
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();

  const Rect body = IpodTheme::deviceBodyRect(renderer);
  const Rect lcd = IpodTheme::lcdRect(renderer);
  const int bodyX = body.x;
  const int bodyY = body.y;
  const int bodyW = body.width;
  const int bodyH = body.height;
  renderer.drawRoundedRect(bodyX, bodyY, bodyW, bodyH, 2, 28, true);
  renderer.drawRoundedRect(bodyX + 3, bodyY + 3, bodyW - 6, bodyH - 6, 1, 25, true);

  // Top Monochrome iPod LCD Bezel
  const int lcdX = lcd.x;
  const int lcdY = lcd.y;
  const int lcdW = lcd.width;
  const int lcdH = lcd.height;
  renderer.fillRoundedRect(lcdX - 3, lcdY - 3, lcdW + 6, lcdH + 6, 10, Color::Black);
  renderer.fillRoundedRect(lcdX, lcdY, lcdW, lcdH, 7, Color::White);

  // LCD Top Status Strip: "Now Paused" + Pause bars || + Date
  const int hdrH = 28;
  renderer.fillRectDither(lcdX + 2, lcdY + 2, lcdW - 4, hdrH - 2, Color::LightGray);
  renderer.drawLine(lcdX + 1, lcdY + hdrH, lcdX + lcdW - 1, lcdY + hdrH, 2, true);
  // Pause bars icon ||
  renderer.fillRect(lcdX + 12, lcdY + 10, 4, 14, true);
  renderer.fillRect(lcdX + 19, lcdY + 10, 4, 14, true);
  renderer.drawText(UI_10_FONT_ID, lcdX + 30, lcdY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, "Now Paused",
                    true, EpdFontFamily::BOLD);

  uint16_t year = 0;
  uint8_t month = 0, day = 0;
  if (getLocalRtcDate(year, month, day)) {
    static constexpr const char* kMon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char dBuf[20];
    snprintf(dBuf, sizeof(dBuf), "%s %u", kMon[month - 1], static_cast<unsigned>(day));
    const int dw = renderer.getTextWidth(SMALL_FONT_ID, dBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, lcdX + lcdW - dw - 12, lcdY + (hdrH - renderer.getLineHeight(SMALL_FONT_ID)) / 2,
                      dBuf, true, EpdFontFamily::BOLD);
  }

  const std::string path = resolveSleepBookPath(currentBookPath);
  RecentBook book = path.empty() ? RecentBook{} : recentBookForPath(path);
  const BookReadingStats bookStats = path.empty() ? BookReadingStats{} : loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const float rawPct = path.empty() ? -1.0f : RecentBookProgress::loadPercent(book);
  const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

  // Left: Book Cover Artwork (or crisp hardcover book jacket — NEVER empty!); Right: Track Info + Scrub Bar
  const int artW = std::min(148, std::max(48, (lcdW - 36) * 38 / 100));
  const int artH = std::min(212, std::max(48, lcdH - hdrH - 110));
  const int artX = lcdX + 18;
  const int artY = lcdY + hdrH + 16;
  if (!path.empty()) {
    drawSleepBookCoverOrJacket(renderer, book, path, pct, artX, artY, artW, artH, true, 4);
  } else {
    RecentBook emptyPlaceholder{"", "Now Paused", "Select a book", ""};
    BaseTheme::drawBookCoverJacketFallback(renderer, emptyPlaceholder, artX, artY, artW, artH, -1.0f, 4);
  }

  const int infoX = artX + artW + 16;
  const int infoW = std::max(24, lcdX + lcdW - infoX - 14);
  int iy = artY + 4;
  const int ipodInfoMaxY = artY + artH - 42;
  const std::string title = book.title.empty() ? "Ready to Read" : book.title;
  const int titleFont = BaseTheme::bookTitleFontFor(UI_12_FONT_ID, title.c_str());
  const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, title.c_str());
  const int effTitleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, title.c_str());
  iy += titlePad;
  const auto tLines = renderer.wrappedText(titleFont, title.c_str(), infoW, 3, EpdFontFamily::BOLD);
  for (const auto& l : tLines) {
    if (iy + effTitleLH > ipodInfoMaxY) break;
    renderer.drawText(titleFont, infoX, iy, l.c_str(), true, EpdFontFamily::BOLD);
    iy += effTitleLH + 3;
  }
  const int authPad = BaseTheme::cjkTopPad(renderer, UI_10_FONT_ID, book.author.c_str());
  const int effAuthLH = BaseTheme::effectiveTextLineHeight(renderer, UI_10_FONT_ID, book.author.c_str());
  if (!book.author.empty() && iy + authPad + effAuthLH + 4 <= ipodInfoMaxY) {
    const auto aVis = renderer.truncatedText(UI_10_FONT_ID, book.author.c_str(), infoW, EpdFontFamily::ITALIC);
    renderer.drawText(UI_10_FONT_ID, infoX, iy + 4 + authPad, aVis.c_str(), true, EpdFontFamily::ITALIC);
    iy += authPad + effAuthLH + 10;
  } else {
    iy += 8;
  }

  // Useful book reading info filling the open right-hand iPod LCD space!
  if (iy + 46 < artY + artH) {
    renderer.drawLine(infoX, iy, infoX + infoW, iy, true);
    iy += 8;
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    char line1[40];
    if (bookStats.totalReadingSeconds >= 3600) {
      snprintf(line1, sizeof(line1), "Time: %uh %um", static_cast<unsigned>(bookStats.totalReadingSeconds / 3600),
               static_cast<unsigned>((bookStats.totalReadingSeconds % 3600) / 60));
    } else {
      snprintf(line1, sizeof(line1), "Time: %u min", static_cast<unsigned>(bookStats.totalReadingSeconds / 60));
    }
    renderer.drawText(SMALL_FONT_ID, infoX, iy, line1, true, EpdFontFamily::BOLD);
    iy += smallLH + 4;

    char line2[40];
    snprintf(line2, sizeof(line2), "Pages: %u", static_cast<unsigned>(bookStats.totalPagesTurned));
    renderer.drawText(SMALL_FONT_ID, infoX, iy, line2, true);
    iy += smallLH + 4;

    ReadingStatsDateTime today;
    const uint16_t streakDays =
        getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
    if (iy + smallLH <= artY + artH) {
      char line3[40];
      if (streakDays > 0) {
        snprintf(line3, sizeof(line3), "Streak: %ud  ·  Batt %d%%", static_cast<unsigned>(streakDays),
                 std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100));
      } else {
        snprintf(line3, sizeof(line3), "Battery: %d%%", std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100));
      }
      const auto l3Vis = renderer.truncatedText(SMALL_FONT_ID, line3, infoW);
      renderer.drawText(SMALL_FONT_ID, infoX, iy, l3Vis.c_str(), true);
    }
  }

  // Authentic Classic iPod Scrub Bar at bottom of LCD
  const int scrubX = lcdX + 20;
  const int scrubW = lcdW - 40;
  const int scrubY = lcdY + lcdH - 42;
  renderer.drawRoundedRect(scrubX, scrubY, scrubW, 12, 1, 5, true);
  const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(scrubW - 4));
  if (fillW > 0) {
    renderer.fillRoundedRect(scrubX + 2, scrubY + 2, fillW, 8, 3, Color::LightGray);
    renderer.fillRect(scrubX + 2, scrubY + 4, fillW, 4, true);
  }
  const int knobX = scrubX + 2 + std::clamp(fillW, 4, scrubW - 6);
  const int kx[4] = {knobX, knobX + 5, knobX, knobX - 5};
  const int ky[4] = {scrubY + 1, scrubY + 6, scrubY + 11, scrubY + 6};
  renderer.fillPolygon(kx, ky, 4, true);
  char pL[12], pR[12];
  snprintf(pL, sizeof(pL), "%.0f%%", pct);
  snprintf(pR, sizeof(pR), "-%.0f%%", std::max(0.0f, 100.0f - pct));
  renderer.drawText(SMALL_FONT_ID, scrubX, scrubY + 16, pL, true, EpdFontFamily::BOLD);
  const int rw = renderer.getTextWidth(SMALL_FONT_ID, pR);
  renderer.drawText(SMALL_FONT_ID, scrubX + scrubW - rw, scrubY + 16, pR, true);

  // Bottom Half: Big Centered Classic Click Wheel (fast integer renderer!)
  const Rect wheel = IpodTheme::clickWheelRect(renderer);
  const int cx = wheel.x + wheel.width / 2;
  const int cy = wheel.y + wheel.height / 2;
  const int rOuter = wheel.width / 2;
  const int rInner = rOuter * 36 / 100;
  if (rOuter >= 52) {
    drawFastClickWheel(renderer, cx, cy, rOuter, rInner);
    const int midR = (rOuter + rInner) / 2;
    const char* topLbl = "MENU";
    renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, topLbl, EpdFontFamily::BOLD) / 2,
                      cy - midR - renderer.getLineHeight(UI_10_FONT_ID) / 2, topLbl, true, EpdFontFamily::BOLD);
    // |<< left
    const int lx = cx - midR;
    renderer.fillRect(lx - 13, cy - 6, 3, 13, true);
    const int l1x[3] = {lx - 10, lx - 1, lx - 1}, l1y[3] = {cy, cy - 6, cy + 6};
    const int l2x[3] = {lx, lx + 9, lx + 9}, l2y[3] = {cy, cy - 6, cy + 6};
    renderer.fillPolygon(l1x, l1y, 3, true);
    renderer.fillPolygon(l2x, l2y, 3, true);
    // >>| right
    const int rx = cx + midR;
    const int r1x[3] = {rx - 9, rx - 9, rx}, r1y[3] = {cy - 6, cy + 6, cy};
    const int r2x[3] = {rx + 1, rx + 1, rx + 10}, r2y[3] = {cy - 6, cy + 6, cy};
    renderer.fillPolygon(r1x, r1y, 3, true);
    renderer.fillPolygon(r2x, r2y, 3, true);
    renderer.fillRect(rx + 10, cy - 6, 3, 13, true);
    // Play/pause symbols at the bottom of the wheel
    const int by = cy + midR;
    const int ptx[3] = {cx - 11, cx - 11, cx - 1}, pty[3] = {by - 6, by + 6, by};
    renderer.fillPolygon(ptx, pty, 3, true);
    renderer.fillRect(cx + 3, by - 6, 3, 13, true);
    renderer.fillRect(cx + 9, by - 6, 3, 13, true);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderPokeballSleepScreen() const {
  // Separate Pokéball Sleep Screen: Thrown Pokéball mid-flight with dynamic speed arcs,
  // dramatic comic voice callout "I choose you!" below, and CJK/Myanmar-safe Trainer Reading Card!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const int pad = 22;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  const int innerX = pad + 20;
  const int innerW = frameW - 40;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 20, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 16, true);

  // Top Header Strip: Owner Name (left) + Mini Battery % (right)
  const int hdrY = pad + 16;
  const int hdrH = 24;
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "TRAINER";
  const auto ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, innerW - 92, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, innerX, hdrY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, ownerVis.c_str(),
                    true, EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, innerX + innerW, hdrY + hdrH / 2, true);
  renderer.drawLine(innerX, hdrY + hdrH + 8, innerX + innerW, hdrY + hdrH + 8, true);

  // Centered Date right under the header
  char dateBuf[48];
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  const int dateY = hdrY + hdrH + 18;
  const int dW = renderer.getTextWidth(BITTER_14_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(BITTER_14_FONT_ID, (screenW - dW) / 2, dateY, dateBuf, true, EpdFontFamily::BOLD);

  // Full uncropped 224x224 Pokéball mid-throw with dynamic motion swoosh lines!
  const int ballW = CustomPhotoArt::kPokeballArtWidth;
  const int ballH = CustomPhotoArt::kPokeballArtHeight;
  const int bx = (screenW - ballW) / 2 + 12;
  const int by = dateY + renderer.getLineHeight(BITTER_14_FONT_ID) + 20;

  // Dynamic thrown-ball speed streaks & motion sparkles trailing off to the upper-left
  for (int s = 0; s < 5; ++s) {
    const int sx = bx - 54 + s * 8;
    const int sy = by + 32 + s * 36;
    const int len = 44 - (s & 1) * 14;
    renderer.drawLine(sx, sy - 14, sx + len, sy, 2, true);
  }
  // Small comic energy sparkles around the hurled ball
  auto drawSpark = [&](int x, int y, int r) {
    renderer.drawLine(x - r, y, x + r, y, true);
    renderer.drawLine(x, y - r, x, y + r, true);
  };
  drawSpark(bx - 16, by + 18, 6);
  drawSpark(bx + ballW + 10, by + 28, 7);
  drawSpark(bx + ballW + 6, by + ballH - 36, 5);

  BaseTheme::drawMonoImageRle(renderer, bx, by, ballW, ballH, CustomPhotoArt::kPokeballArt,
                              sizeof(CustomPhotoArt::kPokeballArt), true);

  // Sleek floating shadow underneath the thrown Pokéball
  const int shCx = bx + ballW / 2;
  const int shCy = by + ballH + 18;
  const int shRx = 62;
  const int shRy = 7;
  for (int dy = -shRy; dy <= shRy; ++dy) {
    const float ny = static_cast<float>(dy) / static_cast<float>(shRy);
    const int hw = static_cast<int>(std::sqrt(std::max(0.0f, 1.0f - ny * ny)) * shRx);
    for (int dx = -hw; dx <= hw; ++dx) {
      if (((dx + dy) & 1) == 0) {
        renderer.drawPixel(shCx + dx, shCy + dy, true);
      }
    }
  }

  // Stylized Trainer Voice Callout: "I choose you!" directly below the thrown ball!
  const char* shout = "I choose you!";
  const int shoutFont = BITTER_16_FONT_ID;
  const int shoutW = renderer.getTextWidth(shoutFont, shout, EpdFontFamily::BOLD_ITALIC);
  const int shoutH = renderer.getLineHeight(shoutFont);
  const int shoutPillW = std::min(innerW - 12, shoutW + 52);
  const int shoutPillH = shoutH + 18;
  const int shoutPillX = (screenW - shoutPillW) / 2;
  const int shoutPillY = shCy + 18;
  // Expressive voice burst lines flanking the callout
  renderer.drawLine(shoutPillX - 18, shoutPillY + 6, shoutPillX - 6, shoutPillY + 12, 2, true);
  renderer.drawLine(shoutPillX - 22, shoutPillY + shoutPillH / 2, shoutPillX - 7, shoutPillY + shoutPillH / 2, 2, true);
  renderer.drawLine(shoutPillX - 18, shoutPillY + shoutPillH - 6, shoutPillX - 6, shoutPillY + shoutPillH - 12, 2, true);
  renderer.drawLine(shoutPillX + shoutPillW + 18, shoutPillY + 6, shoutPillX + shoutPillW + 6, shoutPillY + 12, 2, true);
  renderer.drawLine(shoutPillX + shoutPillW + 22, shoutPillY + shoutPillH / 2, shoutPillX + shoutPillW + 7,
                    shoutPillY + shoutPillH / 2, 2, true);
  renderer.drawLine(shoutPillX + shoutPillW + 18, shoutPillY + shoutPillH - 6, shoutPillX + shoutPillW + 6,
                    shoutPillY + shoutPillH - 12, 2, true);

  renderer.fillRoundedRect(shoutPillX + 3, shoutPillY + 3, shoutPillW, shoutPillH, 14, Color::Black);
  renderer.fillRoundedRect(shoutPillX, shoutPillY, shoutPillW, shoutPillH, 14, Color::White);
  renderer.drawRoundedRect(shoutPillX, shoutPillY, shoutPillW, shoutPillH, 2, 14, true);
  renderer.drawText(shoutFont, (screenW - shoutW) / 2, shoutPillY + (shoutPillH - shoutH) / 2, shout, true,
                    EpdFontFamily::BOLD_ITALIC);

  // Bottom Trainer Reading Card (unified across all sleep screens!)
  const std::string path = resolveSleepBookPath(currentBookPath);
  const int cardH = 248;
  const int cardY = pad + frameH - cardH - 16;
  drawSpideyStyleReadingCard(renderer, path, innerX, cardY, innerW, cardH);

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderTcgCardSleepScreen() const {
  // Zoomed-In Full-Screen Pokémon TCG Card Sleep Screen (paired with TCG Card Home UI!):
  // Fills the 480x800 display directly as ONE giant close-up collector card with ZERO extra header/footer card,
  // deterministic-random NO.0XXX per book, centered cover art, live attack/reading stats & Running Pikachu!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const std::string path = resolveSleepBookPath(currentBookPath);
  const RecentBook book = path.empty() ? RecentBook{"", "Collector's Edition", "Open any book", ""} : recentBookForPath(path);
  const BookReadingStats bookStats = path.empty() ? BookReadingStats{} : loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
  const float rawPct = path.empty() ? -1.0f : RecentBookProgress::loadPercent(book);
  const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;
  const unsigned dexNo = BaseTheme::bookDexNumber(book);

  // Giant full-bleed 5:7 Collector Card frame filling the screen!
  const int pad = 16;
  const int cardX = pad;
  const int cardY = pad;
  const int cardW = screenW - pad * 2;
  const int cardH = screenH - pad * 2;
  const int innerX = cardX + 14;
  const int innerY = cardY + 14;
  const int innerW = cardW - 28;
  const int innerH = cardH - 28;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  // Outer silver-gray holographic TCG card border
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, 22, Color::LightGray);
  renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 3, 22, true);
  renderer.fillRoundedRect(innerX, innerY, innerW, innerH, 14, Color::White);
  renderer.drawRoundedRect(innerX, innerY, innerW, innerH, 2, 14, true);

  // 1) Top TCG Header Row: [STAGE 1]  Book Title  [HP 100 ⚡]
  const int hdrY = innerY + 14;
  const int badgeW = 68;
  const int badgeH = 22;
  renderer.fillRoundedRect(innerX + 12, hdrY, badgeW, badgeH, 7, Color::Black);
  const char* stageLbl = "STAGE 1";
  const int stW = renderer.getTextWidth(SMALL_FONT_ID, stageLbl, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, innerX + 12 + (badgeW - stW) / 2, hdrY + (badgeH - smallLH) / 2, stageLbl, false,
                    EpdFontFamily::BOLD);

  const int hpVal = std::max(10, static_cast<int>(pct + 0.5f));
  char hpBuf[16];
  snprintf(hpBuf, sizeof(hpBuf), "HP %d", hpVal);
  const int hpW = renderer.getTextWidth(UI_12_FONT_ID, hpBuf, EpdFontFamily::BOLD);
  const int orbR = 13;
  const int orbCx = innerX + innerW - 14 - orbR;
  const int orbCy = hdrY + badgeH / 2 + 2;
  renderer.fillRoundedRect(orbCx - orbR, orbCy - orbR, orbR * 2, orbR * 2, orbR, Color::LightGray);
  renderer.drawRoundedRect(orbCx - orbR, orbCy - orbR, orbR * 2, orbR * 2, 2, orbR, true);
  const int bx1[3] = {orbCx + 2, orbCx - 5, orbCx + 1};
  const int by1[3] = {orbCy - 8, orbCy + 1, orbCy + 1};
  const int bx2[3] = {orbCx - 1, orbCx + 5, orbCx - 2};
  const int by2[3] = {orbCy - 1, orbCy - 1, orbCy + 8};
  renderer.fillPolygon(bx1, by1, 3, true);
  renderer.fillPolygon(bx2, by2, 3, true);
  renderer.drawText(UI_12_FONT_ID, orbCx - orbR - hpW - 8, hdrY - 1, hpBuf, true, EpdFontFamily::BOLD);

  const int titleX = innerX + 12 + badgeW + 10;
  const int titleMaxW = std::max(60, (orbCx - orbR - hpW - 16) - titleX);
  const int titleFont = BaseTheme::bookTitleFontFor(BITTER_14_FONT_ID, book.title.c_str());
  const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
  const std::string titleVis = renderer.truncatedText(titleFont, book.title.c_str(), titleMaxW, EpdFontFamily::BOLD);
  renderer.drawText(titleFont, titleX, hdrY + titlePad, titleVis.c_str(), true, EpdFontFamily::BOLD);

  // 2) Large Recessed Metallic Artwork Window (Book cover dead-centered, sized cleanly so Sleeping Pikachu has zero text overlap!)
  const int artX = innerX + 16;
  const int artY = hdrY + badgeH + 14;
  const int artW = innerW - 32;
  const int artH = 342;
  renderer.fillRectDither(artX - 4, artY - 4, artW + 8, artH + 8, Color::LightGray);
  renderer.drawRect(artX - 4, artY - 4, artW + 8, artH + 8, true);
  renderer.fillRect(artX, artY, artW, artH, false);
  renderer.drawRect(artX, artY, artW, artH, true);

  if (!path.empty()) {
    drawSleepBookCoverOrJacket(renderer, book, path, pct, artX + 10, artY + 10, artW - 20, artH - 20, true, 6);
  } else {
    BaseTheme::drawBookCoverJacketFallback(renderer, book, artX + 64, artY + 34, artW - 128, artH - 68, -1.0f, 6);
  }

  // 3) Pokédex Spec Strip directly under artwork: "NO.0XXX · E-BOOK · PAGE XXX"
  const int specY = artY + artH + 10;
  const int specH = 26;
  renderer.fillRoundedRect(artX, specY, artW, specH, 6, Color::LightGray);
  renderer.drawRoundedRect(artX, specY, artW, specH, 1, 6, true);
  char specBuf[72];
  snprintf(specBuf, sizeof(specBuf), "NO.%04u  ·  %s  ·  PAGE %u", dexNo,
           book.author.empty() ? "E-BOOK" : book.author.c_str(),
           static_cast<unsigned>(bookStats.totalPagesTurned));
  const auto specVis = renderer.truncatedText(SMALL_FONT_ID, specBuf, artW - 16, EpdFontFamily::BOLD);
  const int specPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, specVis.c_str());
  const int spW = renderer.getTextWidth(SMALL_FONT_ID, specVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, artX + (artW - spW) / 2,
                    specY + std::max(2, (specH - smallLH) / 2) + (specPad > 0 ? 1 : 0), specVis.c_str(), true,
                    EpdFontFamily::BOLD);

  // 4) Two Authentic TCG Move Rows (Reading Time & Streak / Battery!)
  int moveY = specY + specH + 18;
  auto drawMoveRow = [&](int energyCount, const char* moveName, const char* moveSub, const char* dmgText) {
    for (int e = 0; e < energyCount; ++e) {
      const int ex = artX + 10 + e * 22;
      const int ey = moveY + 10;
      renderer.fillRoundedRect(ex - 9, ey - 9, 18, 18, 9, Color::LightGray);
      renderer.drawRoundedRect(ex - 9, ey - 9, 18, 18, 1, 9, true);
      renderer.fillRoundedRect(ex - 3, ey - 3, 6, 6, 3, Color::Black);
    }
    const int dw = renderer.getTextWidth(BITTER_14_FONT_ID, dmgText, EpdFontFamily::BOLD);
    renderer.drawText(BITTER_14_FONT_ID, artX + artW - dw, moveY, dmgText, true, EpdFontFamily::BOLD);
    const int mx = artX + 10 + energyCount * 22 + 8;
    const int maxMW = std::max(60, (artX + artW - dw - 10) - mx);
    const auto mVis = renderer.truncatedText(UI_12_FONT_ID, moveName, maxMW, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, mx, moveY, mVis.c_str(), true, EpdFontFamily::BOLD);
    if (moveSub && moveSub[0] != '\0') {
      const auto subVis = renderer.truncatedText(SMALL_FONT_ID, moveSub, artW - 12);
      renderer.drawText(SMALL_FONT_ID, artX + 6, moveY + renderer.getLineHeight(UI_12_FONT_ID) + 4, subVis.c_str(),
                        true);
      moveY += renderer.getLineHeight(UI_12_FONT_ID) + smallLH + 16;
    } else {
      moveY += renderer.getLineHeight(UI_12_FONT_ID) + 14;
    }
  };

  char timeDmg[20];
  if (bookStats.totalReadingSeconds >= 3600) {
    snprintf(timeDmg, sizeof(timeDmg), "%uh%um", static_cast<unsigned>(bookStats.totalReadingSeconds / 3600),
             static_cast<unsigned>((bookStats.totalReadingSeconds % 3600) / 60));
  } else {
    snprintf(timeDmg, sizeof(timeDmg), "%um", static_cast<unsigned>(bookStats.totalReadingSeconds / 60));
  }
  char streakDmg[20];
  snprintf(streakDmg, sizeof(streakDmg), "%ud", static_cast<unsigned>(streakDays));
  char dateLine[48];
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  formatSleepDateLine(dateLine, sizeof(dateLine), year, month, day);

  drawMoveRow(1, "Quick Read", dateLine, timeDmg);
  renderer.drawLine(artX, moveY - 8, artX + artW, moveY - 8, true);
  char battSub[48];
  snprintf(battSub, sizeof(battSub), "Battery %d%%  ·  Press Power to wake",
           std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100));
  drawMoveRow(2, "Reading Streak", battSub, streakDmg);

  // 5) Sleeping Pikachu resting at the book's exact reading progress % position (zero overlap with text above!)
  const int footY = innerY + innerH - smallLH - 10;
  const int trackLineY = footY - 20;
  const int trackStartX = artX + 10;
  const int trackEndX = artX + artW - 10;
  const int trackSpan = std::max(40, trackEndX - trackStartX);
  const int filledEndX = trackStartX + static_cast<int>((pct / 100.0f) * static_cast<float>(trackSpan));
  // Solid progress line up to Sleeping Pikachu, dotted line ahead, mini Pokéballs at ends
  renderer.fillRect(trackStartX, trackLineY - 1, std::max(0, filledEndX - trackStartX), 3, true);
  for (int dx = filledEndX + 4; dx < trackEndX; dx += 7) {
    renderer.fillRect(dx, trackLineY, 3, 1, true);
  }
  BaseTheme::drawPokeball(renderer, trackStartX - 2, trackLineY, 5, true);
  BaseTheme::drawPokeball(renderer, trackEndX + 2, trackLineY, 5, pct >= 99.0f);

  const int spW2 = CustomPhotoArt::kSleepingPikaArtWidth;
  const int spH2 = CustomPhotoArt::kSleepingPikaArtHeight;
  const int pikaX = std::clamp(filledEndX - spW2 / 2, artX + 4, artX + artW - spW2 - 4);
  const int pikaY = trackLineY - spH2 + 2;
  BaseTheme::drawMonoImage(renderer, pikaX, pikaY, spW2, spH2, CustomPhotoArt::kSleepingPikaArt, true);
  const int zzX = (pikaX + spW2 + 20 <= artX + artW) ? (pikaX + spW2 + 2) : (pikaX - 20);
  renderer.drawText(SMALL_FONT_ID, zzX, pikaY + 6, "zZ", true, EpdFontFamily::BOLD);

  // 6) Collector Footer Bar: Owner · #0XXX · %.0f%%
  renderer.drawLine(artX, footY - 6, artX + artW, footY - 6, true);
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "TRAINER";
  renderer.drawText(SMALL_FONT_ID, artX, footY, owner, true, EpdFontFamily::BOLD);
  char footRight[28];
  snprintf(footRight, sizeof(footRight), "#%04u  ·  %.0f%%", dexNo, pct);
  const int frW = renderer.getTextWidth(SMALL_FONT_ID, footRight, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, artX + artW - frW, footY, footRight, true, EpdFontFamily::BOLD);

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
void SleepActivity::renderSpecialSleepScreen() const {
  // "Special" Sleep Screen: Pokemon Sleep Meadow Diorama (Sleeping Pikachu with z Z Z surrounded by
  // Mew, Snorlax, Cubone, Charmander, Mareep & Bulbasaur on Pokemon Sleep grass) + useful reading info!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const int pad = 20;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 14, true);

  // Top Header Strip: Owner Name (left) + Mini Battery % (right)
  const int innerX = pad + 20;
  const int innerW = frameW - 40;
  const int hdrY = pad + 16;
  const int hdrH = 24;
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "SPECIAL";
  const std::string ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, innerW - 92, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, innerX, hdrY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, ownerVis.c_str(),
                    true, EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, innerX + innerW, hdrY + hdrH / 2, true);
  renderer.drawLine(innerX, hdrY + hdrH + 8, innerX + innerW, hdrY + hdrH + 8, true);

  // Clean Date centered beneath header
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  const int dateY = hdrY + hdrH + 16;
  const int dateW = renderer.getTextWidth(UI_12_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, (screenW - dateW) / 2, dateY, dateBuf, true, EpdFontFamily::BOLD);

  // Centerpiece: 400x368 Pokemon Sleep Meadow Diorama (Pikachu + z Z Z + Mew, Snorlax, Cubone, Charmander, Mareep, Bulbasaur!)
  const int artW = CustomPhotoArt::kSleepingPikachuArtWidth;
  const int artH = CustomPhotoArt::kSleepingPikachuArtHeight;
  const int artX = (screenW - artW) / 2;
  const int artY = dateY + renderer.getLineHeight(UI_12_FONT_ID) + 12;
  BaseTheme::drawMonoImageRle(renderer, artX, artY, artW, artH, CustomPhotoArt::kSleepingPikachuArt,
                              sizeof(CustomPhotoArt::kSleepingPikachuArt), true);

  // Peaceful sleep status pill directly beneath the meadow diorama
  const char* sleepLbl = SETTINGS.sleepScreenText[0] != '\0' ? SETTINGS.sleepScreenText : "SWEET DREAMS  ·  SLEEPING";
  const auto sleepVis = renderer.truncatedText(SMALL_FONT_ID, sleepLbl, innerW - 24, EpdFontFamily::BOLD);
  const int slW = renderer.getTextWidth(SMALL_FONT_ID, sleepVis.c_str(), EpdFontFamily::BOLD);
  const int pillW = slW + 26;
  const int pillH = renderer.getLineHeight(SMALL_FONT_ID) + 10;
  const int pillY = artY + artH + 12;
  renderer.fillRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, pillH / 2, Color::LightGray);
  renderer.drawRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, 1, pillH / 2, true);
  renderer.drawText(SMALL_FONT_ID, (screenW - slW) / 2, pillY + 5, sleepVis.c_str(), true, EpdFontFamily::BOLD);

  // Bottom Reading Info Card: Current Book Cover Thumbnail + Title, Author, Progress Bar & Mini Stats!
  const std::string path = resolveSleepBookPath(currentBookPath);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;

  const int cardX = innerX;
  const int cardW = innerW;
  const int availCardTop = pillY + pillH + 14;
  const int availCardBot = pad + frameH - 16;
  const int cardH = std::min(152, availCardBot - availCardTop);
  const int cardY = availCardBot - cardH;
  if (cardH >= 92) {
    renderer.fillRoundedRect(cardX, cardY, cardW, cardH, 12, Color::White);
    renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 1, 12, true);

    if (!path.empty()) {
      const RecentBook book = recentBookForPath(path);
      const BookReadingStats bookStats = loadBookStatsForPath(path);
      const float rawPct = RecentBookProgress::loadPercent(book);
      const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

      const int covH = std::min(120, cardH - 22);
      const int covW = (covH * 2) / 3;
      const int covX = cardX + 12;
      const int covY = cardY + (cardH - covH) / 2;
      drawSleepBookCoverOrJacket(renderer, book, path, pct, covX, covY, covW, covH, true, 4);

      const int cx = covX + covW + 14;
      const int cw = (cardX + cardW - 14) - cx;
      int cy = cardY + 12;
      const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
      const int statY = cardY + cardH - smallLH - 10;
      const int barY = statY - 18;

      const int titleFont = BaseTheme::bookTitleFontFor(UI_12_FONT_ID, book.title.c_str());
      const int effTitleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, book.title.c_str());
      const auto tLines = renderer.wrappedText(titleFont, book.title.c_str(), cw, 2, EpdFontFamily::BOLD);
      for (const auto& l : tLines) {
        if (cy + effTitleLH > barY - 8) break;
        renderer.drawText(titleFont, cx, cy, l.c_str(), true, EpdFontFamily::BOLD);
        cy += effTitleLH + 3;
      }

      const int effAuthLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, book.author.c_str());
      if (!book.author.empty() && cy + effAuthLH + 2 <= barY - 6) {
        const auto aVis = renderer.truncatedText(SMALL_FONT_ID, book.author.c_str(), cw, EpdFontFamily::ITALIC);
        renderer.drawText(SMALL_FONT_ID, cx, cy + 2, aVis.c_str(), true, EpdFontFamily::ITALIC);
      }

      drawSleepProgressBar(renderer, cx, barY, cw, pct, 9);

      char statsLine[64];
      formatCompactSleepStats(bookStats, streakDays, statsLine, sizeof(statsLine));
      const auto sVis = renderer.truncatedText(SMALL_FONT_ID, statsLine, cw, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cx, statY, sVis.c_str(), true, EpdFontFamily::BOLD);
    } else {
      const int cx = cardX + 16;
      const int cw = cardW - 32;
      const char* ready = "Ready for your next chapter";
      const int rw = renderer.getTextWidth(UI_12_FONT_ID, ready, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, cx + (cw - rw) / 2, cardY + cardH / 2 - 18, ready, true, EpdFontFamily::BOLD);
      char streakBuf[48];
      snprintf(streakBuf, sizeof(streakBuf), "READING STREAK: %u DAYS", static_cast<unsigned>(streakDays));
      const int sw = renderer.getTextWidth(SMALL_FONT_ID, streakBuf);
      renderer.drawText(SMALL_FONT_ID, cx + (cw - sw) / 2, cardY + cardH / 2 + 10, streakBuf, true);
    }
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderSpideySleepScreen() const {
  // Spidey Sleep Screen: Exact comic Resting Spider-Man lounging right atop the Date & Reading Info Card!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const int pad = 22;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 14, true);

  // Subtle comic corner spider webs in top-left & top-right corners
  for (int side = 0; side < 2; ++side) {
    const int ox = side == 0 ? pad + 7 : screenW - pad - 7;
    const int oy = pad + 7;
    const int dir = side == 0 ? 1 : -1;
    renderer.drawLine(ox, oy, ox + dir * 64, oy + 12, true);
    renderer.drawLine(ox, oy, ox + dir * 48, oy + 48, true);
    renderer.drawLine(ox, oy, ox + dir * 12, oy + 64, true);
    for (int r : {22, 42, 60}) {
      const int a = (r * 92) / 100;
      const int b = (r * 38) / 100;
      const int d7 = (r * 70) / 100;
      renderer.drawLine(ox + dir * a, oy + b, ox + dir * d7, oy + d7, true);
      renderer.drawLine(ox + dir * d7, oy + d7, ox + dir * b, oy + a, true);
    }
  }

  // Top Status Bar: Owner Name (centered cleanly between webs) + Mini Battery bottom-right of header
  const int innerX = pad + 22;
  const int innerW = frameW - 44;
  const int topY = pad + 26;
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "SPIDEY";
  const auto ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, innerW - 140, EpdFontFamily::BOLD);
  const int ow = renderer.getTextWidth(UI_10_FONT_ID, ownerVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, (screenW - ow) / 2, topY, ownerVis.c_str(), true, EpdFontFamily::BOLD);

  // Bold Editorial Date prominently displayed in the upper half
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  const int dateY = topY + 56;
  const int dateW = renderer.getTextWidth(BITTER_16_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(BITTER_16_FONT_ID, (screenW - dateW) / 2, dateY, dateBuf, true, EpdFontFamily::BOLD);

  // Battery pill neatly centered under the date
  const int battPct = std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100);
  char battLbl[28];
  snprintf(battLbl, sizeof(battLbl), "BATTERY %d%%", battPct);
  const int bw = renderer.getTextWidth(SMALL_FONT_ID, battLbl, EpdFontFamily::BOLD);
  const int bPillW = bw + 24;
  const int bPillH = renderer.getLineHeight(SMALL_FONT_ID) + 10;
  const int bPillY = dateY + renderer.getLineHeight(BITTER_16_FONT_ID) + 14;
  renderer.fillRoundedRect((screenW - bPillW) / 2, bPillY, bPillW, bPillH, bPillH / 2, Color::LightGray);
  renderer.drawRoundedRect((screenW - bPillW) / 2, bPillY, bPillW, bPillH, 1, bPillH / 2, true);
  renderer.drawText(SMALL_FONT_ID, (screenW - bw) / 2, bPillY + 5, battLbl, true, EpdFontFamily::BOLD);

  // Exact Resting Spidey (400x132) lounging RIGHT ON TOP OF the Reading Info Card ledge!
  const int artW = CustomPhotoArt::kSpideySleepArtWidth;
  const int artH = CustomPhotoArt::kSpideySleepArtHeight;
  const int artX = (screenW - artW) / 2;
  const int cardH = 264;
  const int cardY = pad + frameH - cardH - 22;
  const int artY = cardY - artH + 4;  // Arms rest flush along the top border of the Reading Card!
  BaseTheme::drawMonoImageRle(renderer, artX, artY, artW, artH, CustomPhotoArt::kSpideySleepArt,
                              sizeof(CustomPhotoArt::kSpideySleepArt), true);

  // Comic speech bubble right above resting Spidey ("Press Power to wake!")
  const char* spideyBubble = "Press Power to wake!";
  const int bubW = std::min(innerW - 40, renderer.getTextWidth(SMALL_FONT_ID, spideyBubble, EpdFontFamily::BOLD) + 32);
  const int bubH = renderer.getLineHeight(SMALL_FONT_ID) + 16;
  const int bubX = std::min(innerX + innerW - bubW - 8, screenW / 2 - bubW / 2 + 24);
  const int bubY = std::max(bPillY + bPillH + 16, artY - bubH - 22);
  drawComicSpeechBubble(renderer, bubX, bubY, bubW, bubH, bubX + bubW / 2 - 12, screenW / 2 - 14, artY + 12,
                        spideyBubble, SMALL_FONT_ID);

  // Unified Reading Info Card directly beneath Spidey's resting arms (saves flash & unifies design!)
  const int cardX = innerX;
  const int cardW = innerW;
  const std::string path = resolveSleepBookPath(currentBookPath);
  drawSpideyStyleReadingCard(renderer, path, cardX, cardY, cardW, cardH);

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}
#endif

void SleepActivity::renderRetroStageSleepScreen() const {
  // Game & Watch: Super Mario Bros. Sleeping Mario — real embedded photo pasted directly into the LCD screen!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  // Outer sleek Game & Watch rounded handheld faceplate
  const int bodyX = 18, bodyY = 20, bodyW = screenW - 36, bodyH = screenH - 40;
  renderer.fillRoundedRect(bodyX, bodyY, bodyW, bodyH, 20, Color::LightGray);
  renderer.drawRoundedRect(bodyX, bodyY, bodyW, bodyH, 3, 20, true);
  renderer.fillRoundedRect(bodyX + 10, bodyY + 10, bodyW - 20, bodyH - 20, 14, Color::White);
  renderer.drawRoundedRect(bodyX + 10, bodyY + 10, bodyW - 20, bodyH - 20, 1, 14, true);

  // Top Faceplate Strip: [GAME & WATCH] badge (left) | SUPER MARIO BROS. (center) | Battery + pills (right)
  const int topY = bodyY + 22;
  const int badgeLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int badgeX = bodyX + 20;
  const int badgeW = 94;
  const int badgeH = std::max(48, badgeLH * 2 + 12);
  renderer.fillRoundedRect(badgeX, topY, badgeW, badgeH, 6, Color::White);
  renderer.drawRoundedRect(badgeX, topY, badgeW, badgeH, 2, 6, true);
  const char* gwL1 = "GAME &";
  const char* gwL2 = "WATCH";
  const int gwL1W = renderer.getTextWidth(SMALL_FONT_ID, gwL1, EpdFontFamily::BOLD);
  const int gwL2W = renderer.getTextWidth(SMALL_FONT_ID, gwL2, EpdFontFamily::BOLD);
  const int gwBlockY = topY + (badgeH - (badgeLH * 2 + 2)) / 2;
  renderer.drawText(SMALL_FONT_ID, badgeX + (badgeW - gwL1W) / 2, gwBlockY, gwL1, true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, badgeX + (badgeW - gwL2W) / 2, gwBlockY + badgeLH + 2, gwL2, true,
                    EpdFontFamily::BOLD);

  // Mini battery readout + classic side oval pills cleanly on top-right
  const int rightEdge = bodyX + bodyW - 20;
  drawSleepMiniBattery(renderer, rightEdge, topY + 11, true);
  for (int b = 0; b < 2; ++b) {
    renderer.fillRoundedRect(rightEdge - 40, topY + 25 + b * 13, 40, 9, 4, Color::LightGray);
    renderer.drawRoundedRect(rightEdge - 40, topY + 25 + b * 13, 40, 9, 1, 4, true);
  }

  // Center "SUPER MARIO BROS." cleanly in the exact gap between the badge and battery zone (never overlaps!)
  const int midLeft = badgeX + badgeW + 8;
  const int midRight = rightEdge - 76;
  const int midW = std::max(80, midRight - midLeft);
  const auto gwTitleVis = renderer.truncatedText(UI_10_FONT_ID, "SUPER MARIO BROS.", midW, EpdFontFamily::BOLD);
  const int tw = renderer.getTextWidth(UI_10_FONT_ID, gwTitleVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, midLeft + (midW - tw) / 2,
                    topY + (badgeH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, gwTitleVis.c_str(), true,
                    EpdFontFamily::BOLD);

  // Recessed Game & Watch LCD Screen showcasing the real Sleeping Mario photo!
  const int artW = CustomPhotoArt::kSleepingMarioArtWidth;
  const int artH = CustomPhotoArt::kSleepingMarioArtHeight;
  const int lcdW = artW + 16;
  const int lcdH = artH + 16;
  const int lcdX = (screenW - lcdW) / 2;
  const int lcdY = topY + 68;
  renderer.fillRoundedRect(lcdX - 5, lcdY - 5, lcdW + 10, lcdH + 10, 12, Color::Black);
  renderer.fillRoundedRect(lcdX, lcdY, lcdW, lcdH, 8, Color::White);
  BaseTheme::drawMonoImageRle(renderer, lcdX + 8, lcdY + 8, artW, artH, CustomPhotoArt::kSleepingMarioArt,
                              sizeof(CustomPhotoArt::kSleepingMarioArt), true);

  // Classic [Nintendo] pill right under the LCD bezel
  const int ninY = lcdY + lcdH + 18;
  const char* ninTxt = "Nintendo";
  const int ninW = renderer.getTextWidth(UI_10_FONT_ID, ninTxt, EpdFontFamily::BOLD) + 28;
  renderer.drawRoundedRect((screenW - ninW) / 2, ninY, ninW, 26, 2, 13, true);
  renderer.drawText(UI_10_FONT_ID, (screenW - ninW) / 2 + 14,
                    ninY + (26 - renderer.getLineHeight(UI_10_FONT_ID)) / 2, ninTxt, true, EpdFontFamily::BOLD);

  // Clean Date centered beneath [Nintendo]
  char dateBuf[48];
  uint16_t y = 2026;
  uint8_t m = 12, d = 3;
  formatSleepDateLine(dateBuf, sizeof(dateBuf), y, m, d);
  const int dateW = renderer.getTextWidth(UI_12_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, (screenW - dateW) / 2, ninY + 36, dateBuf, true, EpdFontFamily::BOLD);

  const std::string path = resolveSleepBookPath(currentBookPath);
  const RecentBook book = path.empty() ? RecentBook{} : recentBookForPath(path);
  const BookReadingStats bookStats = path.empty() ? BookReadingStats{} : loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
  const float rawPct = path.empty() ? -1.0f : RecentBookProgress::loadPercent(book);
  const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

  // Lower Faceplate: Symmetrical Game & Watch Controls (D-Pad left, Retro Stats Display center, B & A right)
  const int ctrlCy = bodyY + bodyH - 148;
  const int dpCx = bodyX + 86;
  renderer.fillRoundedRect(dpCx - 15, ctrlCy - 44, 30, 88, 5, Color::LightGray);
  renderer.fillRoundedRect(dpCx - 44, ctrlCy - 15, 88, 30, 5, Color::LightGray);
  renderer.drawRoundedRect(dpCx - 15, ctrlCy - 44, 30, 88, 2, 5, true);
  renderer.drawRoundedRect(dpCx - 44, ctrlCy - 15, 88, 30, 2, 5, true);
  renderer.fillRoundedRect(dpCx - 9, ctrlCy - 9, 18, 18, 9, Color::White);

  // Center Retro Handheld Digital Stats Panel between D-Pad & A/B buttons!
  const int statBoxW = 136;
  const int statBoxH = 82;
  const int statBoxX = (screenW - statBoxW) / 2 - 4;
  const int statBoxY = ctrlCy - statBoxH / 2 + 2;
  renderer.fillRoundedRect(statBoxX, statBoxY, statBoxW, statBoxH, 8, Color::LightGray);
  renderer.drawRoundedRect(statBoxX, statBoxY, statBoxW, statBoxH, 1, 8, true);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  char timeVal[20], pgVal[20], stVal[20];
  if (bookStats.totalReadingSeconds >= 3600) {
    snprintf(timeVal, sizeof(timeVal), "TIME %uh%um", static_cast<unsigned>(bookStats.totalReadingSeconds / 3600),
             static_cast<unsigned>((bookStats.totalReadingSeconds % 3600) / 60));
  } else {
    snprintf(timeVal, sizeof(timeVal), "TIME %u min", static_cast<unsigned>(bookStats.totalReadingSeconds / 60));
  }
  snprintf(pgVal, sizeof(pgVal), "PAGES %u", static_cast<unsigned>(bookStats.totalPagesTurned));
  snprintf(stVal, sizeof(stVal), "STREAK %ud", static_cast<unsigned>(streakDays));
  const char* gwLines[3] = {timeVal, pgVal, stVal};
  for (int i = 0; i < 3; ++i) {
    const auto v = renderer.truncatedText(SMALL_FONT_ID, gwLines[i], statBoxW - 14, EpdFontFamily::BOLD);
    const int vw = renderer.getTextWidth(SMALL_FONT_ID, v.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, statBoxX + (statBoxW - vw) / 2, statBoxY + 10 + i * (smallLH + 5), v.c_str(), true,
                      EpdFontFamily::BOLD);
  }

  const int btnBx = bodyX + bodyW - 118;
  const int btnAx = bodyX + bodyW - 58;
  for (int i = 0; i < 2; ++i) {
    const int bx = (i == 0) ? btnBx : btnAx;
    const int by = ctrlCy + 4;
    renderer.fillRoundedRect(bx - 21, by - 21, 42, 42, 21, Color::LightGray);
    renderer.drawRoundedRect(bx - 21, by - 21, 42, 42, 2, 21, true);
    const char* bLbl = (i == 0) ? "B" : "A";
    const int bw = renderer.getTextWidth(SMALL_FONT_ID, bLbl, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, bx - bw / 2, by + 26, bLbl, true, EpdFontFamily::BOLD);
  }

  // Bottom Stage Book Bar: Title + Progress Bar + % cleanly centered along the lower faceplate!
  if (!path.empty()) {
    const int barCardX = bodyX + 24;
    const int barCardW = bodyW - 48;
    const int barCardH = 58;
    const int barCardY = bodyY + bodyH - barCardH - 18;
    renderer.fillRoundedRect(barCardX, barCardY, barCardW, barCardH, 10, Color::White);
    renderer.drawRoundedRect(barCardX, barCardY, barCardW, barCardH, 1, 10, true);

    const auto tVis = renderer.truncatedText(UI_10_FONT_ID, book.title.c_str(), barCardW - 24, EpdFontFamily::BOLD);
    const int tW = renderer.getTextWidth(UI_10_FONT_ID, tVis.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, barCardX + (barCardW - tW) / 2, barCardY + 8, tVis.c_str(), true,
                      EpdFontFamily::BOLD);

    char pBuf[12];
    snprintf(pBuf, sizeof(pBuf), "%.0f%%", pct);
    const int pW = renderer.getTextWidth(SMALL_FONT_ID, pBuf, EpdFontFamily::BOLD);
    const int pBarX = barCardX + 16;
    const int pBarY = barCardY + barCardH - 20;
    const int pBarW = std::max(80, barCardW - 32 - pW - 10);
    renderer.drawRoundedRect(pBarX, pBarY + 3, pBarW, 8, 1, 4, true);
    const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(pBarW - 4));
    if (fillW > 0) renderer.fillRoundedRect(pBarX + 2, pBarY + 5, fillW, 4, 2, Color::Black);
    renderer.drawText(SMALL_FONT_ID, barCardX + barCardW - 16 - pW, pBarY - 1, pBuf, true, EpdFontFamily::BOLD);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderThemeMatchSleepScreen() const {
  // "Same as UI Theme": Signature custom sleep screens for character/specialty themes,
  // and lightweight Live Theme Mirror (Option 3) for all normal UI themes!
  const auto theme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  switch (theme) {
    case CrossPointSettings::UI_THEME::PIKACHU:
      return renderTcgCardSleepScreen();
    case CrossPointSettings::UI_THEME::IPOD:
      return renderIpodPlayerSleepScreen();
    case CrossPointSettings::UI_THEME::MARIO:
      return renderRetroStageSleepScreen();
    case CrossPointSettings::UI_THEME::ROUNDEDRAFF:
      return renderDinoSleepScreen();
    case CrossPointSettings::UI_THEME::BOOK:
      return renderBookshelfSleepScreen();
    case CrossPointSettings::UI_THEME::PHOTO_ALBUM:
      return renderPhotoAlbumSleepScreen();
    case CrossPointSettings::UI_THEME::ZEN:
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
      return renderSpideySleepScreen();
#else
      return renderThemeMirrorSleepScreen();
#endif
    default:
      return renderThemeMirrorSleepScreen();
  }
}

void SleepActivity::renderThemeMirrorSleepScreen() const {
  // Option 3: Lightweight Live Theme Mirror — reuses the active UI theme's own Home cover centerpiece directly
  // (100% matching visual style, zero duplicated drawing code!) and replaces awake menus & button hints with
  // a calm Spidey-inspired sleep header & reading footer card.
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);

  // Clean Top Sleep Strip: Owner Name (left) + Compact Date (center, never truncates!) + Mini Battery (right)
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  char compactDate[28];
  if (getLocalRtcDate(year, month, day)) {
    snprintf(compactDate, sizeof(compactDate), "%04u.%02u.%02u", static_cast<unsigned>(year),
             static_cast<unsigned>(month), static_cast<unsigned>(day));
  } else {
    snprintf(compactDate, sizeof(compactDate), "%s", dateBuf);
  }
  const int hdrY = 8;
  const int hdrH = 22;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "SLEEPING";
  const auto ownerVis = renderer.truncatedText(SMALL_FONT_ID, owner, 130, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, 22, hdrY + (hdrH - smallLH) / 2, ownerVis.c_str(), true, EpdFontFamily::BOLD);
  const auto dateVis = renderer.truncatedText(SMALL_FONT_ID, compactDate, 180, EpdFontFamily::BOLD);
  const int dateW = renderer.getTextWidth(SMALL_FONT_ID, dateVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, (screenW - dateW) / 2, hdrY + (hdrH - smallLH) / 2, dateVis.c_str(), true,
                    EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, screenW - 22, hdrY + hdrH / 2, true);
  renderer.drawLine(20, hdrY + hdrH + 4, screenW - 20, hdrY + hdrH + 4, true);

  // Gather recent books matching the active theme's expected count (putting active book first)
  RECENT_BOOKS.ensureLoaded();
  const std::string path = resolveSleepBookPath(currentBookPath);
  std::vector<RecentBook> books;
  const int maxBooks = std::max(1, metrics.homeRecentBooksCount);
  if (!path.empty()) {
    books.push_back(recentBookForPath(path));
  }
  for (const auto& rb : RECENT_BOOKS.getBooks()) {
    if (static_cast<int>(books.size()) >= maxBooks) break;
    if (!path.empty() && rb.path == path) continue;
    books.push_back(rb);
  }

  const BookReadingStats bookStats = path.empty() ? BookReadingStats{} : loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const float rawPct = (!books.empty()) ? RecentBookProgress::loadPercent(books[0]) : -1.0f;
  const bool hasBookStats = (bookStats.totalReadingSeconds > 0 || bookStats.totalPagesTurned > 0);

  // Calm Sleep Footer Card anchored at bottom (replaces Home menu buttons & button hints)
  const int footerH = 158;
  const int footerY = screenH - footerH - 22;
  const int mirrorAreaTop = hdrY + hdrH + 10;
  const int mirrorAreaH = std::max(260, footerY - mirrorAreaTop - 14);
  const int mirrorH = std::min(metrics.homeCoverTileHeight, mirrorAreaH);
  const int mirrorY = mirrorAreaTop + (mirrorAreaH - mirrorH) / 2;

  const bool isSpideyMirror =
      (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::SLEEP_SPIDEY) ||
      (activeTheme == CrossPointSettings::UI_THEME::ZEN);
  bool dummyRendered = false;
  bool dummyStored = false;
  bool dummyRestored = false;
  // On Sleep Spidey: pass -2 so Hanging Spidey hides (leaving his empty dangling web — he fell straight down!).
  // Bookshelf keeps book 0 active; Carousel centers book 0; others render calmly unfocused (-1).
  const int selectorIdx =
      isSpideyMirror
          ? -2
          : ((activeTheme == CrossPointSettings::UI_THEME::BOOK ||
              activeTheme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL)
                 ? 0
                 : -1);
  GUI.drawRecentBookCover(
      renderer, Rect{0, mirrorY, screenW, mirrorH}, books, selectorIdx, dummyRendered, dummyStored, dummyRestored,
      []() { return false; }, hasBookStats ? &bookStats : nullptr, rawPct, &globalStats, nullptr);

  // Draw Spidey-inspired crisp Sleep Footer Card (Status pill + TIME | PAGES | STREAK + Wake prompt)
  const int cardX = 22;
  const int cardW = screenW - 44;
  renderer.fillRoundedRect(cardX, footerY, cardW, footerH, 14, Color::White);
  renderer.drawRoundedRect(cardX, footerY, cardW, footerH, 2, 14, true);

  // On Sleep Spidey (or Spidey Theme Mirror): adorable fallen-asleep Chibi Spidey resting straight below
  // where Hanging Spidey was (right side of the Reading Stats border) with his speech bubble on the left!
  if (isSpideyMirror) {
    const int spW = CustomPhotoArt::kSleepingChibiSpideyArtWidth;
    const int spH = CustomPhotoArt::kSleepingChibiSpideyArtHeight;
    const int spX = cardX + cardW - spW - 14;
    const int spY = footerY - spH + 5;
    BaseTheme::drawMonoImage(renderer, spX, spY, spW, spH, CustomPhotoArt::kSleepingChibiSpideyArt, true);

    const char* spTxt = "Press Power to wake!";
    const int bW = renderer.getTextWidth(SMALL_FONT_ID, spTxt, EpdFontFamily::BOLD) + 28;
    const int bH = smallLH + 14;
    const int bX = std::max(cardX + 12, spX - bW - 14);
    const int bY = footerY - bH - 18;
    drawComicSpeechBubble(renderer, bX, bY, bW, bH, bX + bW - 22, spX + 14, spY + 18, spTxt, SMALL_FONT_ID);
  }

  const char* sleepLbl = SETTINGS.sleepScreenText[0] != '\0' ? SETTINGS.sleepScreenText : "SLEEPING  ·  Z Z Z";
  const auto sleepVis = renderer.truncatedText(SMALL_FONT_ID, sleepLbl, cardW - 48, EpdFontFamily::BOLD);
  const int slW = renderer.getTextWidth(SMALL_FONT_ID, sleepVis.c_str(), EpdFontFamily::BOLD);
  const int pillW = slW + 26;
  const int pillH = smallLH + 10;
  const int pillY = footerY + 14;
  renderer.fillRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, pillH / 2, Color::LightGray);
  renderer.drawRoundedRect((screenW - pillW) / 2, pillY, pillW, pillH, 1, pillH / 2, true);
  renderer.drawText(SMALL_FONT_ID, (screenW - slW) / 2, pillY + 5, sleepVis.c_str(), true, EpdFontFamily::BOLD);

  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
  const SleepStatsStyle statsStyle =
      isSpideyMirror ? SleepStatsStyle::Comic : sleepStatsStyleForTheme(activeTheme);
  drawSleepStatsPills(renderer, cardX + 16, pillY + pillH + 14, cardW - 32, 50, bookStats, streakDays, statsStyle);

  if (!isSpideyMirror) {
    const char* wakeHint = "Press Power to wake";
    const int whW = renderer.getTextWidth(SMALL_FONT_ID, wakeHint);
    renderer.drawText(SMALL_FONT_ID, (screenW - whW) / 2, footerY + footerH - smallLH - 8, wakeHint, true);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderDinoSleepScreen() const {
  // Unique Chrome Dino (chrome://dino) Sleep Screen paired with RoundedRaff:
  // Exact Spidey-inspired outer frame & bottom Reading Card + authentic Chrome Dino offline desert game stage!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const int pad = 22;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 14, true);

  const int innerX = pad + 22;
  const int innerW = frameW - 44;
  const int topY = pad + 20;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Top Header: Owner Name (or CHROME://DINO) + Editorial Date + Battery Pill
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "CHROME://DINO";
  const auto ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, innerW - 40, EpdFontFamily::BOLD);
  const int ow = renderer.getTextWidth(UI_10_FONT_ID, ownerVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, (screenW - ow) / 2, topY, ownerVis.c_str(), true, EpdFontFamily::BOLD);

  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  const int dateY = topY + 34;
  const int dateW = renderer.getTextWidth(BITTER_16_FONT_ID, dateBuf, EpdFontFamily::BOLD);
  renderer.drawText(BITTER_16_FONT_ID, (screenW - dateW) / 2, dateY, dateBuf, true, EpdFontFamily::BOLD);

  const int battPct = std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100);
  char battLbl[28];
  snprintf(battLbl, sizeof(battLbl), "BATTERY %d%%", battPct);
  const int bw = renderer.getTextWidth(SMALL_FONT_ID, battLbl, EpdFontFamily::BOLD);
  const int bPillW = bw + 24;
  const int bPillH = smallLH + 10;
  const int bPillY = dateY + renderer.getLineHeight(BITTER_16_FONT_ID) + 10;
  renderer.fillRoundedRect((screenW - bPillW) / 2, bPillY, bPillW, bPillH, bPillH / 2, Color::LightGray);
  renderer.drawRoundedRect((screenW - bPillW) / 2, bPillY, bPillW, bPillH, 1, bPillH / 2, true);
  renderer.drawText(SMALL_FONT_ID, (screenW - bw) / 2, bPillY + 5, battLbl, true, EpdFontFamily::BOLD);

  // Bottom Reading Info Card (exact clean Spidey layout & placement!)
  const std::string path = resolveSleepBookPath(currentBookPath);
  const int cardH = 264;
  const int cardY = pad + frameH - cardH - 22;
  drawSpideyStyleReadingCard(renderer, path, innerX, cardY, innerW, cardH);

  // --- Authentic Chrome Dino Desert Game Stage (above the Reading Card) ---
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const BookReadingStats bookStats = path.empty() ? BookReadingStats{} : loadBookStatsForPath(path);
  const int stageTop = bPillY + bPillH + 18;
  const int groundY = cardY - 26;

  // 1) Top-right Chrome Retro Scoreboard: HI 00473  00045 (live reading pages!)
  const unsigned hiScore = std::min(99999u, static_cast<unsigned>(globalStats.totalPagesTurned));
  const unsigned curScore = std::min(99999u, static_cast<unsigned>(bookStats.totalPagesTurned));
  char scoreBuf[36];
  snprintf(scoreBuf, sizeof(scoreBuf), "HI %05u   %05u", hiScore, curScore);
  const int scW = renderer.getTextWidth(UI_12_FONT_ID, scoreBuf, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, innerX + innerW - scW - 2, stageTop, scoreBuf, true, EpdFontFamily::BOLD);

  // 2) Sleepy Night Sky Crescent Moon + Pixel Sparkle Stars (upper-left)
  const int moonX = innerX + 26;
  const int moonY = stageTop + 14;
  renderer.fillRoundedRect(moonX - 11, moonY - 11, 22, 22, 11, Color::Black);
  renderer.fillRoundedRect(moonX - 4, moonY - 13, 18, 18, 9, Color::White);
  auto drawPixelStar = [&](int sx, int sy) {
    renderer.fillRect(sx - 3, sy, 7, 1, true);
    renderer.fillRect(sx, sy - 3, 1, 7, true);
  };
  drawPixelStar(innerX + 66, stageTop + 8);
  drawPixelStar(innerX + 104, stageTop + 26);
  drawPixelStar(innerX + 146, stageTop + 10);

  // 3) Authentic Stepped Pixel Chrome Clouds (16x7 outline sprite @ scale 3 = 48x21)
  static constexpr uint16_t kChromeCloudBlack[7] = {
      0x03C0, 0x0420, 0x1818, 0x2004, 0x4002, 0x8001, 0xFFFF,
  };
  BaseTheme::drawBitSprite(renderer, innerX + 76, stageTop + 56, 3, kChromeCloudBlack, nullptr, nullptr, 16, 7, true);
  BaseTheme::drawBitSprite(renderer, innerX + innerW - 68, stageTop + 42, 3, kChromeCloudBlack, nullptr, nullptr, 16,
                           7, true);

  // 4) Centered Chrome Sleep Banner + Classic Circular Restart/Wake Icon (lifted higher for generous clearance!)
  const char* sleepTitle =
      SETTINGS.sleepScreenText[0] != '\0' ? SETTINGS.sleepScreenText : "S  L  E  E  P  I  N  G";
  const auto stVis = renderer.truncatedText(BITTER_14_FONT_ID, sleepTitle, innerW - 16, EpdFontFamily::BOLD);
  const int stW = renderer.getTextWidth(BITTER_14_FONT_ID, stVis.c_str(), EpdFontFamily::BOLD);
  const int bannerY = stageTop + 82;
  renderer.drawText(BITTER_14_FONT_ID, (screenW - stW) / 2, bannerY, stVis.c_str(), true, EpdFontFamily::BOLD);

  // Classic Chrome rounded square Restart / Wake button icon
  const int btnW = 44;
  const int btnH = 36;
  const int btnX = (screenW - btnW) / 2;
  const int btnY = bannerY + renderer.getLineHeight(BITTER_14_FONT_ID) + 10;
  renderer.fillRoundedRect(btnX, btnY, btnW, btnH, 8, Color::Black);
  const int rcx = btnX + btnW / 2;
  const int rcy = btnY + btnH / 2;
  renderer.fillRoundedRect(rcx - 10, rcy - 10, 20, 20, 10, Color::White);
  renderer.fillRoundedRect(rcx - 6, rcy - 6, 12, 12, 6, Color::Black);
  // Open gap in top-right quadrant + arrowhead for classic circular replay icon
  renderer.fillRect(rcx + 2, rcy - 11, 10, 9, true);
  const int ax[3] = {rcx + 4, rcx + 12, rcx + 4};
  const int ay[3] = {rcy - 13, rcy - 7, rcy - 3};
  renderer.fillPolygon(ax, ay, 3, false);

  const char* resumeTxt = "Press Power to continue";
  const int resW = renderer.getTextWidth(SMALL_FONT_ID, resumeTxt);
  renderer.drawText(SMALL_FONT_ID, (screenW - resW) / 2, btnY + btnH + 6, resumeTxt, true);

  // 5) Iconic Chrome Desert Horizon Line + Progress Bar Highlight up to Sleeping Dino!
  const float dinoPct =
      !path.empty() ? std::clamp(RecentBookProgress::loadPercent(recentBookForPath(path)), 0.0f, 100.0f) : 0.0f;
  renderer.fillRect(innerX, groundY, innerW, 2, true);
  for (int gx = innerX + 6; gx < innerX + innerW - 8; gx += 22) {
    renderer.fillRect(gx, groundY + 5, 6, 2, true);
    if (gx + 11 < innerX + innerW - 4) renderer.fillRect(gx + 11, groundY + 9, 3, 2, true);
    if (gx + 16 < innerX + innerW - 4) renderer.fillRect(gx + 16, groundY + 4, 2, 1, true);
  }

  // 6) Exact pixel-art Sleeping Chrome Dino (with built-in stair-step Z Z Z) resting ON the horizon at progress %!
  static constexpr uint16_t kCactusBlack[11] = {
      0x0008, 0x0008, 0x0028, 0x002A, 0x002A, 0x003A, 0x000E, 0x0008, 0x0008, 0x0008, 0x0008,
  };

  const int dinoW = CustomPhotoArt::kSleepingDinoArtW;
  const int dinoH = CustomPhotoArt::kSleepingDinoArtH;
  const int dinoX = innerX + 8 + static_cast<int>((dinoPct / 100.0f) * static_cast<float>(innerW - dinoW - 16));
  const int dinoY = groundY - dinoH + 1;
  // Bold trail behind sleeping Dino showing reading progress along the desert horizon!
  if (dinoX > innerX) {
    renderer.fillRect(innerX, groundY - 1, dinoX - innerX, 3, true);
  }
  BaseTheme::drawMonoImage(renderer, dinoX, dinoY, dinoW, dinoH, CustomPhotoArt::kSleepingDinoArt, true);

  // Desert cacti placed where they never overlap the sleeping Dino
  auto drawCactusIfClear = [&](int cx, int cy, int scale) {
    const int cw = 7 * scale;
    if (cx + cw < dinoX - 8 || cx > dinoX + dinoW + 8) {
      BaseTheme::drawBitSprite(renderer, cx, cy, scale, kCactusBlack, nullptr, nullptr, 7, 11, true);
    }
  };
  drawCactusIfClear(innerX + 188, groundY - 40, 4);
  drawCactusIfClear(innerX + 324, groundY - 30, 3);
  drawCactusIfClear(innerX + 347, groundY - 19, 2);

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderBookshelfSleepScreen() const {
  // Cozy Library Bookshelf Sleep Screen WITH a Rolling Wooden Library Ladder on the right!
  // Crisp double-rounded frame, rolling brass rail + ladder on the right, 2x3 wooden shelves with dead-centered
  // book covers & sleeping perched cat, plus a spacious Japanese-safe Library Reading Info Card below.
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  const int pad = 22;
  const int frameW = screenW - pad * 2;
  const int frameH = screenH - pad * 2;
  renderer.drawRoundedRect(pad, pad, frameW, frameH, 2, 18, true);
  renderer.drawRoundedRect(pad + 5, pad + 5, frameW - 10, frameH - 10, 1, 14, true);

  const int innerX = pad + 18;
  const int innerW = frameW - 36;
  const int hdrY = pad + 16;
  const int hdrH = 24;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Top Header: Owner / Library Name (left) + Date (center) + Mini Battery (right) + Double Editorial Rule
  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  char shortDate[28];
  if (getLocalRtcDate(year, month, day)) {
    snprintf(shortDate, sizeof(shortDate), "%04u.%02u.%02u", static_cast<unsigned>(year), static_cast<unsigned>(month),
             static_cast<unsigned>(day));
  } else {
    snprintf(shortDate, sizeof(shortDate), "%s", dateBuf);
  }
  const char* owner = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "MY LIBRARY";
  const auto ownerVis = renderer.truncatedText(UI_10_FONT_ID, owner, 150, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, innerX, hdrY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, ownerVis.c_str(),
                    true, EpdFontFamily::BOLD);
  const int sdW = renderer.getTextWidth(SMALL_FONT_ID, shortDate, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, (screenW - sdW) / 2 + 12, hdrY + (hdrH - smallLH) / 2, shortDate, true,
                    EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, innerX + innerW, hdrY + hdrH / 2, true);

  const int ruleY = hdrY + hdrH + 8;
  renderer.fillRect(innerX, ruleY, innerW, 2, true);
  renderer.drawLine(innerX, ruleY + 4, innerX + innerW, ruleY + 4, true);

  // --- Cozy Library Bookcase + Rolling Ladder on the RIGHT ---
  const int cardH = 202;
  const int cardY = pad + frameH - cardH - 18;
  const int railY = ruleY + 18;
  const int bookcaseBotY = cardY - 18;

  // Rolling Library Ladder Rail running across the top of the entire bookcase!
  renderer.fillRect(innerX, railY, innerW, 3, true);
  // Subtle bracket mounts holding the rail to the bookcase
  for (int bx : {innerX + 16, innerX + innerW / 2 - 24, innerX + innerW - 18}) {
    renderer.fillRect(bx - 2, railY - 4, 5, 10, true);
  }

  // Rolling Wooden Library Ladder anchored cleanly on the RIGHT side of the bookcase!
  const int ladderW = 46;
  const int ladderX = innerX + innerW - ladderW - 2;
  const int ladderTopY = railY + 2;
  const int ladderBotY = bookcaseBotY;
  // Twin curved top hooks & rolling wheels gripping the brass rail
  for (int rx : {ladderX + 2, ladderX + ladderW - 6}) {
    renderer.fillRoundedRect(rx - 3, railY - 6, 10, 10, 5, Color::Black);
    renderer.fillRoundedRect(rx - 1, railY - 4, 6, 6, 3, Color::White);
    // Vertical wooden ladder stile (rail)
    renderer.fillRect(rx, ladderTopY + 3, 5, ladderBotY - ladderTopY - 3, true);
    renderer.drawLine(rx + 2, ladderTopY + 4, rx + 2, ladderBotY - 1, false);
  }
  // 8 evenly spaced horizontal wooden ladder rungs with crisp shadow detail
  constexpr int kRungs = 8;
  const int rungSpan = ladderBotY - ladderTopY - 32;
  for (int r = 0; r < kRungs; ++r) {
    const int ry = ladderTopY + 22 + (r * rungSpan) / (kRungs - 1);
    renderer.fillRect(ladderX + 5, ry, ladderW - 10, 4, true);
    renderer.drawLine(ladderX + 6, ry + 1, ladderX + ladderW - 7, ry + 1, false);
  }
  // Subtle wooden floor baseboard beneath ladder & shelves
  renderer.fillRect(innerX, bookcaseBotY, innerW, 2, true);

  // --- 2 Cozy Wooden Bookcase Shelves to the LEFT of the Ladder (up to 6 books) ---
  RECENT_BOOKS.ensureLoaded();
  const std::string path = resolveSleepBookPath(currentBookPath);
  std::vector<RecentBook> shelfBooks;
  if (!path.empty()) {
    shelfBooks.push_back(recentBookForPath(path));
  }
  for (const auto& rb : RECENT_BOOKS.getBooks()) {
    if (shelfBooks.size() >= 6) break;
    if (!path.empty() && rb.path == path) continue;
    shelfBooks.push_back(rb);
  }

  const int shelfAreaX = innerX;
  const int shelfAreaW = ladderX - innerX - 14;
  constexpr int kCols = 3;
  constexpr int kRows = 2;
  const int colGap = 14;
  const int slotW = (shelfAreaW - colGap * (kCols - 1)) / kCols;
  const int shelfTopY = railY + 10;
  const int shelfTotalH = bookcaseBotY - shelfTopY - 24;
  const int rowH = shelfTotalH / kRows;
  const int coverTopPad = 10;
  const int coverH = std::min(120, std::max(84, rowH - 34 - coverTopPad));
  const int coverW = std::min(slotW - 6, (coverH * 2) / 3);
  constexpr int kBookRadius = 5;

  for (int r = 0; r < kRows; ++r) {
    const int ledgeY = shelfTopY + r * rowH + coverTopPad + coverH + 4;
    renderer.fillRect(shelfAreaX, ledgeY, shelfAreaW, 3, true);
    renderer.drawLine(shelfAreaX + 3, ledgeY + 5, shelfAreaX + shelfAreaW - 3, ledgeY + 5, true);
  }

  const int visibleCount = static_cast<int>(shelfBooks.size());
  for (int i = 0; i < visibleCount; ++i) {
    const int r = i / kCols;
    const int c = i % kCols;
    const int tileX = shelfAreaX + c * (slotW + colGap);
    const int tileY = shelfTopY + r * rowH;
    const int cx = tileX + (slotW - coverW) / 2;
    const int cy = tileY + coverTopPad;
    const RecentBook& b = shelfBooks[i];

    bool hasCover = false;
    const std::string covPath = BaseTheme::resolveBookCoverBmpPath(b, coverW, coverH);
    if (!covPath.empty()) {
      FsFile f;
      if (Storage.openFileForRead("SLP", covPath, f)) {
        Bitmap bmp(f, true);
        if (bmp.parseHeaders() == BmpReaderError::Ok && bmp.getWidth() > 0 && bmp.getHeight() > 0) {
          renderer.fillRoundedRect(cx, cy, coverW, coverH, kBookRadius, Color::White);
          hasCover = BaseTheme::drawCenteredCoverBitmap(renderer, bmp, cx + 1, cy + 1, coverW - 2, coverH - 2, false,
                                                        kBookRadius, false);
        }
        f.close();
      }
    }
    if (!hasCover) {
      BaseTheme::drawBookCoverJacketFallback(renderer, b, cx, cy, coverW, coverH, -1.0f, kBookRadius);
    }
    renderer.drawRoundedRect(cx, cy, coverW, coverH, i == 0 ? 2 : 1, kBookRadius, true);

    // Crisp single-line book title safely below shelf ledge (CJK/Myanmar-safe clearance!)
    const auto style = (i == 0) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string tVis = renderer.truncatedText(SMALL_FONT_ID, b.title.c_str(), std::max(24, slotW - 2), style);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, tVis.c_str(), style);
    const int namePad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, tVis.c_str());
    const int nameY = cy + coverH + 11 + namePad;
    renderer.drawText(SMALL_FONT_ID, tileX + (slotW - tw) / 2, nameY, tVis.c_str(), true, style);
  }

  // Exact sleeping cat silhouette resting peacefully on the wooden floor at the bottom-left right beside the ladder!
  {
    const int catW = CustomPhotoArt::kSleepingCatArtW;
    const int catH = CustomPhotoArt::kSleepingCatArtH;
    const int catX = std::max(innerX + 8, ladderX - catW - 6);
    const int catY = bookcaseBotY - catH;
    renderer.fillRect(catX - 2, catY - 2, catW + 4, catH + 2, false);
    BaseTheme::drawMonoImage(renderer, catX, catY, catW, catH, CustomPhotoArt::kSleepingCatArt, true);
    renderer.drawText(SMALL_FONT_ID, catX + 6, catY - 14, "zZ", true, EpdFontFamily::BOLD);
  }

  // --- Bottom Cozy Library Sleep & Reading Info Card (generous Japanese-safe vertical spacing!) ---
  const int cardX = innerX;
  const int cardW = innerW;
  renderer.fillRoundedRect(cardX + 3, cardY + 3, cardW, cardH, 14, Color::Black);
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, 14, Color::White);
  renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, 14, true);

  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  ReadingStatsDateTime today;
  const uint16_t streakDays =
      getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;

  if (!path.empty()) {
    const RecentBook active = recentBookForPath(path);
    const BookReadingStats bookStats = loadBookStatsForPath(path);
    const float rawPct = RecentBookProgress::loadPercent(active);
    const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

    const int cx = cardX + 18;
    const int cw = cardW - 36;
    const int stripH = 48;
    const int stripY = cardY + cardH - stripH - 14;
    const int barY = stripY - 22;

    const int titleFont = BaseTheme::bookTitleFontFor(BITTER_14_FONT_ID, active.title.c_str());
    const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, active.title.c_str());
    const int effTitleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, active.title.c_str());
    int ty = cardY + 12 + titlePad;
    const auto tLines = renderer.wrappedText(titleFont, active.title.c_str(), cw, 2, EpdFontFamily::BOLD);
    for (const auto& l : tLines) {
      if (ty + effTitleLH > barY - 10) break;
      const int lw = renderer.getTextWidth(titleFont, l.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(titleFont, cardX + (cardW - lw) / 2, ty, l.c_str(), true, EpdFontFamily::BOLD);
      ty += effTitleLH + 3;
    }

    const int authPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, active.author.c_str());
    const int effAuthLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, active.author.c_str());
    if (!active.author.empty() && ty + authPad + effAuthLH + 4 <= barY - 8) {
      const auto aVis = renderer.truncatedText(SMALL_FONT_ID, active.author.c_str(), cw, EpdFontFamily::ITALIC);
      const int aw = renderer.getTextWidth(SMALL_FONT_ID, aVis.c_str(), EpdFontFamily::ITALIC);
      renderer.drawText(SMALL_FONT_ID, cardX + (cardW - aw) / 2, ty + 2 + authPad, aVis.c_str(), true,
                        EpdFontFamily::ITALIC);
    }

    drawSleepProgressBar(renderer, cx, barY, cw, pct, 10);
    drawSleepStatsPills(renderer, cx, stripY, cw, stripH, bookStats, streakDays, SleepStatsStyle::BookFolio);
  } else {
    const char* msg = SETTINGS.sleepScreenText[0] != '\0' ? SETTINGS.sleepScreenText : "Quiet Library  ·  Sleeping";
    const int mw = renderer.getTextWidth(BITTER_14_FONT_ID, msg, EpdFontFamily::BOLD);
    renderer.drawText(BITTER_14_FONT_ID, cardX + (cardW - mw) / 2, cardY + cardH / 2 - 22, msg, true,
                      EpdFontFamily::BOLD);
    char streakBuf[48];
    snprintf(streakBuf, sizeof(streakBuf), "READING STREAK: %u DAYS", static_cast<unsigned>(streakDays));
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, streakBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + (cardW - sw) / 2, cardY + cardH / 2 + 12, streakBuf, true,
                      EpdFontFamily::BOLD);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderPhotoAlbumSleepScreen() const {
  // Unfolded 3-Tier Zigzag Accordion Photo Album indexing REAL photos from /photo album (.bmp/.jpg/.png)!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  // Soft LightGray tabletop mat backdrop
  renderer.fillRectDither(0, 0, screenW, screenH, Color::LightGray);

  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  char shortDate[28];
  if (getLocalRtcDate(year, month, day)) {
    snprintf(shortDate, sizeof(shortDate), "%04u.%02u.%02u", static_cast<unsigned>(year), static_cast<unsigned>(month),
             static_cast<unsigned>(day));
  } else {
    snprintf(shortDate, sizeof(shortDate), "%s", dateBuf);
  }

  // Clean Top Album Header Card
  const int hdrX = 20;
  const int hdrY = 14;
  const int hdrW = screenW - 40;
  const int hdrH = 42;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.fillRoundedRect(hdrX + 3, hdrY + 3, hdrW, hdrH, 10, Color::Black);
  renderer.fillRoundedRect(hdrX, hdrY, hdrW, hdrH, 10, Color::White);
  renderer.drawRoundedRect(hdrX, hdrY, hdrW, hdrH, 1, 10, true);
  const char* albumTitle = SETTINGS.statusBarName[0] != '\0' ? SETTINGS.statusBarName : "Photo Album";
  const auto titleVis = renderer.truncatedText(UI_10_FONT_ID, albumTitle, 170, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, hdrX + 14, hdrY + (hdrH - renderer.getLineHeight(UI_10_FONT_ID)) / 2,
                    titleVis.c_str(), true, EpdFontFamily::BOLD);
  const int sdW = renderer.getTextWidth(SMALL_FONT_ID, shortDate, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, (screenW - sdW) / 2 + 12, hdrY + (hdrH - smallLH) / 2, shortDate, true,
                    EpdFontFamily::BOLD);
  drawSleepMiniBattery(renderer, hdrX + hdrW - 14, hdrY + hdrH / 2, true);

  // Discover real photos in /photo album (case-insensitive: /photo album, /Photo Album, /photo_album, /photos)
  std::string albumDir;
  std::vector<std::string> albumPhotos;
  if (resolvePhotoAlbumDirectory(albumDir)) {
    collectImageFilesFromDir(albumDir, albumPhotos, 64);
  }
  const size_t startIdx =
      !albumPhotos.empty() ? advanceSleepCycleIndex("/.crosspoint/album_idx.txt", albumPhotos.size(), 2) : 0;

  RECENT_BOOKS.ensureLoaded();
  const auto& recents = RECENT_BOOKS.getBooks();
  const std::string path = resolveSleepBookPath(currentBookPath);

  // 3-Tier Zigzag Accordion Spread (6 crisp framed photo panels!)
  constexpr int kTiers = 3;
  const int tierW = 418;
  const int tierH = 186;
  const int tierGap = 16;
  const int startY = hdrY + hdrH + 16;
  const int tierXPos[kTiers] = {18, screenW - tierW - 18, 18};

  // Draw 3D diagonal paper-fold creases connecting consecutive zigzag tiers first
  for (int t = 0; t < kTiers - 1; ++t) {
    const int yTop = startY + t * (tierH + tierGap) + tierH;
    const int yBot = startY + (t + 1) * (tierH + tierGap);
    const int x0 = tierXPos[t];
    const int x1 = tierXPos[t + 1];
    const int px[4] = {x0 + 10, x0 + tierW - 10, x1 + tierW - 10, x1 + 10};
    const int py[4] = {yTop, yTop, yBot, yBot};
    renderer.fillPolygon(px, py, 4, true);
    const int inx[4] = {x0 + 14, x0 + tierW - 14, x1 + tierW - 14, x1 + 14};
    const int iny[4] = {yTop + 2, yTop + 2, yBot - 2, yBot - 2};
    renderer.fillPolygon(inx, iny, 4, false);
    // Subtle diagonal accordion fold shadow stripes
    for (int fx = std::min(x0, x1) + 22; fx < std::max(x0, x1) + tierW - 22; fx += 10) {
      renderer.drawLine(fx, yTop + 2, fx + (x1 > x0 ? 12 : -12), yBot - 2, true);
    }
  }

  // Draw the 3 stepped accordion tiers (2 framed photos per tier)
  for (int t = 0; t < kTiers; ++t) {
    const int tx = tierXPos[t];
    const int ty = startY + t * (tierH + tierGap);
    renderer.fillRect(tx + 4, ty + 4, tierW, tierH, true);
    renderer.fillRect(tx, ty, tierW, tierH, false);
    renderer.drawRect(tx, ty, tierW, tierH, true);
    renderer.drawRect(tx + 1, ty + 1, tierW - 2, tierH - 2, true);

    // Center fold crease dividing the left & right accordion panels
    const int midX = tx + tierW / 2;
    for (int cy = ty + 6; cy < ty + tierH - 6; cy += 6) {
      renderer.drawLine(midX, cy, midX, cy + 3, true);
    }

    const int padIn = 10;
    const int panelW = (tierW - padIn * 4) / 2;
    const int panelH = tierH - padIn * 2;
    for (int col = 0; col < 2; ++col) {
      const int slotIdx = t * 2 + col;
      const int px = (col == 0) ? (tx + padIn) : (midX + padIn);
      const int py = ty + padIn;
      bool drewPhoto = false;

      if (!albumPhotos.empty()) {
        const std::string& srcPhoto = albumPhotos[(startIdx + static_cast<size_t>(slotIdx)) % albumPhotos.size()];
        const std::string bmpPath = resolveRenderableBmpForPhoto(srcPhoto, panelW, panelH);
        drewPhoto = drawCroppedBmpIntoRect(renderer, bmpPath, px, py, panelW, panelH);
      } else if (!recents.empty()) {
        const RecentBook& rb = recents[static_cast<size_t>(slotIdx) % recents.size()];
        std::string cov = BaseTheme::resolveBookCoverBmpPath(rb, panelW, panelH);
        drewPhoto = drawCroppedBmpIntoRect(renderer, cov, px, py, panelW, panelH);
        if (!drewPhoto) {
          BaseTheme::drawBookCoverJacketFallback(renderer, rb, px, py, panelW, panelH, -1.0f, 0);
          drewPhoto = true;
        }
      }

      if (!drewPhoto) {
        renderer.fillRectDither(px, py, panelW, panelH, Color::LightGray);
        const char* lbl = "PHOTO";
        const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, px + (panelW - lw) / 2, py + (panelH - smallLH) / 2, lbl, true,
                          EpdFontFamily::BOLD);
      }
      renderer.drawRect(px, py, panelW, panelH, true);
    }
  }

  // Bottom Scrapbook Memory Note & Reading Progress Card
  const int noteX = 20;
  const int noteW = screenW - 40;
  const int noteY = startY + kTiers * tierH + (kTiers - 1) * tierGap + 18;
  const int noteH = std::max(84, screenH - noteY - 16);
  renderer.fillRoundedRect(noteX + 4, noteY + 4, noteW, noteH, 12, Color::Black);
  renderer.fillRoundedRect(noteX, noteY, noteW, noteH, 12, Color::White);
  renderer.drawRoundedRect(noteX, noteY, noteW, noteH, 2, 12, true);

  char capBuf[80];
  if (SETTINGS.sleepScreenText[0] != '\0') {
    snprintf(capBuf, sizeof(capBuf), "%s", SETTINGS.sleepScreenText);
  } else if (!albumPhotos.empty()) {
    snprintf(capBuf, sizeof(capBuf), "Memories  ·  %u photos in %s", static_cast<unsigned>(albumPhotos.size()),
             albumDir.c_str());
  } else {
    snprintf(capBuf, sizeof(capBuf), "Add photos to /photo album");
  }
  const auto capVis = renderer.truncatedText(UI_10_FONT_ID, capBuf, noteW - 28, EpdFontFamily::ITALIC);
  const int capW = renderer.getTextWidth(UI_10_FONT_ID, capVis.c_str(), EpdFontFamily::ITALIC);
  renderer.drawText(UI_10_FONT_ID, noteX + (noteW - capW) / 2, noteY + 12, capVis.c_str(), true,
                    EpdFontFamily::ITALIC);

  const int divY = noteY + 12 + renderer.getLineHeight(UI_10_FONT_ID) + 8;
  for (int dx = noteX + 18; dx < noteX + noteW - 18; dx += 6) {
    renderer.drawLine(dx, divY, dx + 3, divY, true);
  }

  const int infoY = divY + 10;
  if (!path.empty()) {
    const RecentBook book = recentBookForPath(path);
    const float rawPct = RecentBookProgress::loadPercent(book);
    const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;
    char bookLine[96];
    snprintf(bookLine, sizeof(bookLine), "%s  ·  %.0f%%", book.title.c_str(), pct);
    const auto bVis = renderer.truncatedText(SMALL_FONT_ID, bookLine, noteW - 32, EpdFontFamily::BOLD);
    const int bPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, bVis.c_str());
    const int bW = renderer.getTextWidth(SMALL_FONT_ID, bVis.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, noteX + (noteW - bW) / 2, infoY + bPad, bVis.c_str(), true, EpdFontFamily::BOLD);
  } else {
    const GlobalReadingStats globalStats = GlobalReadingStats::load();
    ReadingStatsDateTime today;
    const uint16_t streakDays =
        getCurrentLocalReadingStatsDateTime(today) ? globalStats.currentReadingStreak(&today.date) : 0;
    char stBuf[48];
    snprintf(stBuf, sizeof(stBuf), "READING STREAK: %u DAYS", static_cast<unsigned>(streakDays));
    const int stW = renderer.getTextWidth(SMALL_FONT_ID, stBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, noteX + (noteW - stW) / 2, infoY, stBuf, true, EpdFontFamily::BOLD);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
void SleepActivity::renderCharacterPolaroidSleepScreen(const bool isSpidey) const {
  // Collector Character Edition Polaroid Film (Pikachu 3-peek chin / Spidey resting chin)
  // displaying the user's OWN custom photo from /sleep or /photo album (or current book cover fallback)!
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  renderer.clearScreen();

  renderer.fillRectDither(0, 0, screenW, screenH, Color::LightGray);

  uint16_t year = 2026;
  uint8_t month = 12, day = 3;
  char dateBuf[48];
  formatSleepDateLine(dateBuf, sizeof(dateBuf), year, month, day);
  char stampBuf[32];
  if (getLocalRtcDate(year, month, day)) {
    snprintf(stampBuf, sizeof(stampBuf), "%04u.%02u.%02u", static_cast<unsigned>(year), static_cast<unsigned>(month),
             static_cast<unsigned>(day));
  } else {
    snprintf(stampBuf, sizeof(stampBuf), "%s", dateBuf);
  }

  // Clean above-frame Polaroid label + date stamp (no battery/status bar clutter)
  const char* filmHdr = isSpidey ? "Polaroid · Spidey" : "Polaroid · Pikachu";
  const int hdrW = renderer.getTextWidth(BITTER_14_FONT_ID, filmHdr, EpdFontFamily::BOLD);
  const int hdrLH = renderer.getLineHeight(BITTER_14_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int stW = renderer.getTextWidth(SMALL_FONT_ID, stampBuf, EpdFontFamily::BOLD);
  const int hdrPillW = std::max(hdrW, stW) + 36;
  const int hdrPillH = hdrLH + smallLH + 14;
  const int hdrPillX = (screenW - hdrPillW) / 2;
  const int hdrPillY = 14;
  renderer.fillRoundedRect(hdrPillX, hdrPillY, hdrPillW, hdrPillH, 12, Color::White);
  renderer.drawRoundedRect(hdrPillX, hdrPillY, hdrPillW, hdrPillH, 1, 12, true);
  renderer.drawText(BITTER_14_FONT_ID, (screenW - hdrW) / 2, hdrPillY + 6, filmHdr, true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, (screenW - stW) / 2, hdrPillY + hdrLH + 8, stampBuf, true, EpdFontFamily::BOLD);

  // Authentic Polaroid Instant Film Card
  const int polX = 20;
  const int polY = hdrPillY + hdrPillH + 14;
  const int polW = screenW - 40;
  const int polH = screenH - polY - 20;
  constexpr int kFilmRadius = 10;
  renderer.fillRoundedRect(polX + 6, polY + 6, polW, polH, kFilmRadius, Color::Black);
  renderer.fillRoundedRect(polX, polY, polW, polH, kFilmRadius, Color::White);
  renderer.drawRoundedRect(polX, polY, polW, polH, 2, kFilmRadius, true);

  const int filmPad = 20;
  const int chinH = isSpidey ? 196 : 168;
  const int winX = polX + filmPad;
  const int winY = polY + filmPad;
  const int winW = polW - filmPad * 2;
  const int winH = std::max(260, polH - filmPad - chinH);

  // Locate user's custom photo from /sleep, /.sleep, or /photo album (BMP, JPG, PNG all supported!)
  std::vector<std::string> customPhotos;
  std::string dirPath;
  if (resolvePreferredSleepDirectory(dirPath)) {
    collectImageFilesFromDir(dirPath, customPhotos, 64);
  }
  if (customPhotos.empty() && resolvePhotoAlbumDirectory(dirPath)) {
    collectImageFilesFromDir(dirPath, customPhotos, 64);
  }

  bool drewPhoto = false;
  if (!customPhotos.empty()) {
    const size_t idx = advanceSleepCycleIndex("/.crosspoint/pol_idx.txt", customPhotos.size(), 1);
    const std::string bmpPath = resolveRenderableBmpForPhoto(customPhotos[idx], winW, winH);
    drewPhoto = drawCroppedBmpIntoRect(renderer, bmpPath, winX, winY, winW, winH);
  }

  const std::string path = resolveSleepBookPath(currentBookPath);
  const RecentBook book = path.empty() ? RecentBook{} : recentBookForPath(path);
  const float rawPct = path.empty() ? -1.0f : RecentBookProgress::loadPercent(book);
  const float pct = rawPct >= 0.0f ? std::clamp(rawPct, 0.0f, 100.0f) : 0.0f;

  // Fallback gracefully to the active book cover if no custom photo is placed in /sleep or /photo album
  if (!drewPhoto && !path.empty()) {
    RecentBook queryBook = book;
    if (queryBook.path.empty()) queryBook.path = path;
    std::string coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, winW, winH);
    if (coverPath.empty() && Storage.exists(queryBook.path.c_str())) {
      if (SleepCoverAssets::prepareFullCoverForPath(queryBook.path, false, &renderer, false)) {
        coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, winW, winH);
      }
      if (coverPath.empty() && SleepCoverAssets::prepareDashboardCoverForPath(queryBook.path, &renderer)) {
        coverPath = BaseTheme::resolveBookCoverBmpPath(queryBook, winW, winH);
      }
    }
    drewPhoto = drawCroppedBmpIntoRect(renderer, coverPath, winX, winY, winW, winH);
  }
  if (!drewPhoto) {
    RecentBook fallbackBook =
        path.empty() ? RecentBook{"", filmHdr, "Add photos to /sleep or /photo album", ""} : book;
    if (fallbackBook.path.empty()) fallbackBook.path = path;
    BaseTheme::drawBookCoverJacketFallback(renderer, fallbackBook, winX, winY, winW, winH, -1.0f, 0);
  }
  renderer.drawRect(winX, winY, winW, winH, true);
  renderer.drawRect(winX - 1, winY - 1, winW + 2, winH + 2, true);

  // Subtle single-line caption right under the photo window
  char capLine[96];
  if (SETTINGS.sleepScreenText[0] != '\0') {
    snprintf(capLine, sizeof(capLine), "%s", SETTINGS.sleepScreenText);
  } else if (!path.empty() && !book.title.empty()) {
    snprintf(capLine, sizeof(capLine), "%s  ·  %.0f%%", book.title.c_str(), pct);
  } else {
    snprintf(capLine, sizeof(capLine), "%s", dateBuf);
  }
  const int capFont = BaseTheme::bookTitleFontFor(UI_10_FONT_ID, capLine);
  const auto capVis = renderer.truncatedText(capFont, capLine, polW - 44, EpdFontFamily::BOLD);
  const int capW = renderer.getTextWidth(capFont, capVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(capFont, polX + (polW - capW) / 2, winY + winH + 12, capVis.c_str(), true, EpdFontFamily::BOLD);

  // Character Polaroid Chin Artwork!
  if (!isSpidey) {
    // 3 adorable Pikachus peeking across the Polaroid bottom chin!
    const int artW = CustomPhotoArt::kPolaroidPikachuChinWidth;
    const int artH = CustomPhotoArt::kPolaroidPikachuChinHeight;
    const int artX = polX + (polW - artW) / 2;
    const int artY = polY + polH - artH - 4;
    BaseTheme::drawMonoImage(renderer, artX, artY, artW, artH, CustomPhotoArt::kPolaroidPikachuChinArt, true);
  } else {
    // Comic corner webs tucked in bottom corners + iconic Resting Spider-Man across the chin!
    for (int side = 0; side < 2; ++side) {
      const int ox = side == 0 ? polX + 4 : polX + polW - 4;
      const int oy = polY + polH - 4;
      const int dir = side == 0 ? 1 : -1;
      renderer.drawLine(ox, oy, ox + dir * 48, oy - 10, true);
      renderer.drawLine(ox, oy, ox + dir * 36, oy - 36, true);
      renderer.drawLine(ox, oy, ox + dir * 10, oy - 48, true);
      for (int r : {18, 34}) {
        const int a = (r * 92) / 100;
        const int b = (r * 38) / 100;
        const int d7 = (r * 70) / 100;
        renderer.drawLine(ox + dir * a, oy - b, ox + dir * d7, oy - d7, true);
        renderer.drawLine(ox + dir * d7, oy - d7, ox + dir * b, oy - a, true);
      }
    }
    const int artW = CustomPhotoArt::kSpideySleepArtWidth;
    const int artH = CustomPhotoArt::kSpideySleepArtHeight;
    const int artX = polX + (polW - artW) / 2;
    const int artY = polY + polH - artH - 6;
    BaseTheme::drawMonoImageRle(renderer, artX, artY, artW, artH, CustomPhotoArt::kSpideySleepArt,
                              sizeof(CustomPhotoArt::kSpideySleepArt), true);
  }

  if (sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}
#endif

void SleepActivity::renderLastScreenSleepScreen() const {
  const auto pageHeight = renderer.getScreenHeight();
  if (ReaderUtils::readerDarkModeEnabled()) {
    renderer.drawImageInverted(MoonIcon, 0, pageHeight - MOONICON_HEIGHT, MOONICON_WIDTH, MOONICON_HEIGHT);
  } else {
    renderer.drawImage(MoonIcon, 0, pageHeight - MOONICON_HEIGHT, MOONICON_WIDTH, MOONICON_HEIGHT);
  }
  if (gpio.deviceIsX3()) {
    // The controller still holds the displayed page, so its differential base
    // waveform can add the moon without a full-screen flash.
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
}

void SleepActivity::renderBlankSleepScreen() const {
  renderer.clearScreen();
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
}

void SleepActivity::renderOverlaySleepScreen() const {
  // Overlay pictures always use portrait orientation regardless of the reader's orientation preference.
  const auto savedOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Portrait);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const bool shouldUseReaderPageBackground = canSnapshotOverlayBackground;
  const std::string path = shouldUseReaderPageBackground
                               ? (currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath)
                               : std::string{};

  auto renderSavedReaderPage = [&]() -> bool {
    if (path.empty()) {
      return false;
    }

    if (FsHelpers::checkFileExtension(path, ".xtc") || FsHelpers::checkFileExtension(path, ".xtch")) {
      return XtcReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".txt")) {
      return TxtReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".epub")) {
      return EpubReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    return false;
  };
  const bool backgroundSupportsGrayscale =
      FsHelpers::checkFileExtension(path, ".txt") || FsHelpers::checkFileExtension(path, ".epub");
  bool backgroundWasRebuilt = false;
  bool backgroundAvailable = false;

  // Step 1: Restore the screen that was visible before the sleep popup. When
  // that snapshot is unavailable in the reader, rebuild from the saved position.
  if (overlayBackgroundBufferStored) {
    renderer.restoreBwBuffer();
    backgroundAvailable = true;
  } else if (shouldUseReaderPageBackground && !path.empty()) {
    backgroundWasRebuilt = renderSavedReaderPage();
    backgroundAvailable = backgroundWasRebuilt;

    if (!backgroundWasRebuilt) {
      LOG_DBG("SLP", "Page re-render failed, using white background");
      renderer.clearScreen();
    }
  } else {
    LOG_DBG("SLP", "No current screen snapshot available for overlay sleep screen");
    renderer.clearScreen();
  }

  // Remove the live battery strip from the preserved/reconstructed reader page so the
  // overlay sleep screen still shows chapter/progress details without the battery glance target.
  if (shouldUseReaderPageBackground && backgroundAvailable) {
    hideOverlayBatteryStrip(renderer);
  }

  // Step 2: Load the overlay image using the same selection logic as renderCustomSleepScreen.
  // BMP: white pixels are skipped (transparent via drawBitmap), black pixels composited on top.
  // PNG: pixels with alpha < 128 are skipped; opaque pixels are drawn with their grayscale value.
  auto tryDrawOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    FsFile file;
    if (!Storage.openFileForRead("SLP", filename, file)) {
      if (Storage.exists(filename.c_str())) {
        LOG_ERR("SLP", "BMP overlay exists but could not be opened: %s", filename.c_str());
        return OverlayDrawResult::Failed;
      }
      LOG_DBG("SLP", "BMP overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }
    // Keep dithering off here: error diffusion can make nominally white
    // transparent pixels visible over the preserved reader page.
    Bitmap bitmap(file);
    const BmpReaderError parseResult = bitmap.parseHeaders();
    if (parseResult != BmpReaderError::Ok) {
      LOG_ERR("SLP", "BMP overlay header parse failed for %s: %s", filename.c_str(),
              Bitmap::errorToString(parseResult));
      file.close();
      return OverlayDrawResult::Failed;
    }

    int x, y;
    float cropX = 0, cropY = 0;
    if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
      float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);
      if (ratio > screenRatio) {
        x = 0;
        y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
      } else {
        x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
        y = 0;
      }
    } else {
      x = (pageWidth - bitmap.getWidth()) / 2;
      y = (pageHeight - bitmap.getHeight()) / 2;
    }

    // Draw without clearScreen so the reader page remains in the frame buffer beneath
    LOG_INF("SLP", "Drawing BMP overlay: %s", filename.c_str());
    renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY);
    file.close();
    return OverlayDrawResult::Drawn;
  };

  bool pngOverlayGrayscaleDisplayed = false;
  bool pngOverlayFallbackMustUseDefault = false;
  auto tryDrawPngOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    if (!Storage.exists(filename.c_str())) {
      LOG_DBG("SLP", "PNG overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }

    // The reader activity has already released its document/layout state, and
    // Page Overlay has captured the page framebuffer. Its active SD-font glyph
    // cache is therefore regenerable and not needed for the final sleep frame.
    // Free it before PNGdec requests its contiguous decode buffer.
    const uint32_t freeBeforeRelease = ESP.getFreeHeap();
    const uint32_t maxAllocBeforeRelease = ESP.getMaxAllocHeap();
    if (renderer.releaseSdCardFontForLowMemory(SETTINGS.getReaderFontId())) {
      LOG_DBG("SLP", "Released reader font cache for PNG overlay: free=%u->%u maxAlloc=%u->%u", freeBeforeRelease,
              ESP.getFreeHeap(), maxAllocBeforeRelease, ESP.getMaxAllocHeap());
    }

    constexpr size_t MIN_FREE_HEAP = 60 * 1024;  // PNG decoder ~42 KB + overhead
    if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
      LOG_ERR("SLP", "Not enough heap for PNG overlay decoder: %u free, need %u for %s", ESP.getFreeHeap(),
              static_cast<unsigned>(MIN_FREE_HEAP), filename.c_str());
      return OverlayDrawResult::Failed;
    }
    auto png = std::unique_ptr<PNG>(new (std::nothrow) PNG());
    if (!png) {
      LOG_ERR("SLP", "Failed to allocate PNG overlay decoder for %s", filename.c_str());
      return OverlayDrawResult::Failed;
    }

    int rc = png->open(filename.c_str(), pngSleepOpen, pngSleepClose, pngSleepRead, pngSleepSeek, pngOverlayDraw);
    if (rc != PNG_SUCCESS) {
      LOG_ERR("SLP", "PNG overlay open failed for %s: %d", filename.c_str(), rc);
      return OverlayDrawResult::Failed;
    }

    const int srcW = png->getWidth(), srcH = png->getHeight();
    float yScale = 1.0f;
    int dstW = srcW, dstH = srcH;
    if (srcW > pageWidth || srcH > pageHeight) {
      const float scaleX = (float)pageWidth / srcW, scaleY = (float)pageHeight / srcH;
      const float scale = (scaleX < scaleY) ? scaleX : scaleY;
      dstW = (int)(srcW * scale);
      dstH = (int)(srcH * scale);
      yScale = (float)dstH / srcH;
    }

    PngOverlayCtx ctx;
    ctx.renderer = &renderer;
    ctx.screenW = pageWidth;
    ctx.screenH = pageHeight;
    ctx.srcWidth = srcW;
    ctx.dstWidth = dstW;
    ctx.dstX = (pageWidth - dstW) / 2;
    ctx.dstY = (pageHeight - dstH) / 2;
    ctx.yScale = yScale;
    ctx.lastDstY = -1;
    ctx.transparentColor = -2;  // will be resolved on first draw callback (after tRNS is parsed)
    ctx.pngObj = png.get();

    LOG_INF("SLP", "Drawing PNG overlay: %s", filename.c_str());
    rc = png->decode(&ctx, 0);
    png->close();
    if (rc != PNG_SUCCESS) {
      LOG_ERR("SLP", "PNG overlay decode failed for %s: %d", filename.c_str(), rc);
      return OverlayDrawResult::Failed;
    }

    const bool absolute = renderer.supportsAbsoluteGrayscale();
    if (!absolute) return OverlayDrawResult::Drawn;
    if (!(renderer.supportsDirectGrayscale() ? renderer.displayDirectGrayscaleBase()
                                             : renderer.displayAbsoluteGrayscaleBase())) {
      return OverlayDrawResult::Drawn;
    }

    // Absolute gray planes preserve the reader page underneath transparent PNG
    // pixels while rewriting each opaque pixel at its exact four-level tone.
    bool lsbCopied = false;
    const auto grayscaleFallback = [&]() {
      renderer.setRenderMode(GfxRenderer::BW);
      if (lsbCopied) {
        renderer.clearScreen();
        pngOverlayFallbackMustUseDefault = true;
      }
      return lsbCopied ? OverlayDrawResult::Failed : OverlayDrawResult::Drawn;
    };
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      png.reset();
      png = std::unique_ptr<PNG>(new (std::nothrow) PNG());
      if (!png) {
        LOG_ERR("SLP", "Failed to allocate PNG grayscale decoder for %s", filename.c_str());
        return grayscaleFallback();
      }
      rc = png->open(filename.c_str(), pngSleepOpen, pngSleepClose, pngSleepRead, pngSleepSeek, pngOverlayDraw);
      if (rc != PNG_SUCCESS) {
        LOG_ERR("SLP", "PNG grayscale open failed for %s: %d", filename.c_str(), rc);
        return grayscaleFallback();
      }

      ctx.pngObj = png.get();
      ctx.lastDstY = -1;
      ctx.transparentColor = -2;
      renderer.setRenderMode(mode);
      rc = png->decode(&ctx, 0);
      png->close();
      if (rc != PNG_SUCCESS) {
        LOG_ERR("SLP", "PNG grayscale decode failed for %s: %d", filename.c_str(), rc);
        return grayscaleFallback();
      }
      if (mode == GfxRenderer::GRAYSCALE_LSB) {
        renderer.copyGrayscaleLsbBuffers();
        lsbCopied = true;
      } else {
        renderer.copyGrayscaleMsbBuffers();
      }
    }
    renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
    renderer.setRenderMode(GfxRenderer::BW);
    pngOverlayGrayscaleDisplayed = true;
    return OverlayDrawResult::Drawn;
  };

  bool overlayDrawn = false;
  bool overlayCandidateFailed = false;
  SleepImageSelection selection;
  auto trySelectedOverlay = [&](const SleepImageSelection& image) {
    LOG_INF("SLP", "Selected overlay image: %s", image.path.c_str());
    const OverlayDrawResult result = image.isPng ? tryDrawPngOverlay(image.path) : tryDrawOverlay(image.path);
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  };

  if (selectPinnedSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }

  // Page Overlay can mix PNGs and BMPs. PNG decoding needs a sizeable
  // temporary buffer while the reader page is still resident, so an otherwise
  // valid PNG can fail on C3 devices. Try another folder image before using
  // the root/default fallback: use BMP-only after a PNG failure, or validate
  // BMP headers after a failed BMP selection.
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault && overlayCandidateFailed && !selection.path.empty() &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection,
                             /*validateBmpHeaders=*/!selection.isPng,
                             /*bmpOnly=*/selection.isPng)) {
    trySelectedOverlay(selection);
  }

  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawOverlay("/sleep.bmp");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawPngOverlay("/sleep.png");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }

  if (!overlayDrawn) {
    if (overlayCandidateFailed) {
      LOG_ERR("SLP", "Overlay image was found but could not be drawn; falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    if (!backgroundAvailable) {
      LOG_DBG("SLP", "No overlay image or current screen snapshot available, falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    LOG_DBG("SLP", "No overlay image found, displaying background without overlay");
  }

  renderer.setOrientation(savedOrientation);
  if (pngOverlayGrayscaleDisplayed) return;
  // The grayscale re-render has no mask for the overlay image. If an overlay was
  // drawn, keep the composited BW frame intact instead of painting page glyphs
  // over the sleep image.
  const bool shouldRunGrayscalePass = shouldUseReaderPageBackground && backgroundSupportsGrayscale && !overlayDrawn &&
                                      (backgroundWasRebuilt || (overlayBackgroundBufferStored && !path.empty()));
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, !shouldRunGrayscalePass && TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);

  if (!shouldRunGrayscalePass) {
    return;
  }

  if (!renderer.storeBwBuffer()) {
    LOG_ERR("SLP", "Overlay: failed to store BW buffer for grayscale pass");
    return;
  }

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale LSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleLsbBuffers();

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale MSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.restoreBwBuffer();
}
