#include "MarioTheme.h"

#include <Bitmap.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "activities/reader/BookReadingStats.h"
#include "activities/reader/GlobalReadingStats.h"
#include "components/TouchRegistry.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "images/CustomPhotoArt.h"

namespace {
// Authentic NES Super Mario Bros. fluffy cloud sprite (16x9, closed crisp outline + LightGray belly shade)
constexpr uint16_t kMarioCloudBlack[9] = {
    0x07E0, 0x0810, 0x300C, 0x4002, 0x8001, 0x8001, 0x8001, 0x4002, 0x3FFC,
};
constexpr uint16_t kMarioCloudGray[9] = {
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1FF8, 0x3FFC, 0x0000,
};
constexpr uint16_t kMarioCloudWhite[9] = {
    0x0000, 0x07E0, 0x0FF0, 0x3FFC, 0x7FFE, 0x7FFE, 0x6006, 0x0000, 0x0000,
};

// Tiny classic NES coin sprite (6x8) for the top HUD
constexpr uint16_t kMarioCoinBlack[8] = {
    0x1E, 0x33, 0x2D, 0x2D, 0x2D, 0x2D, 0x33, 0x1E,
};
constexpr uint16_t kMarioCoinWhite[8] = {
    0x00, 0x0C, 0x12, 0x12, 0x12, 0x12, 0x0C, 0x00,
};

// Classic NES Super Mario Level-Up Mushroom selection cursor (16x16)
constexpr uint16_t kMarioMushroomBlack[16] = {
    0x07E0, 0x1E78, 0x3C3C, 0x6426, 0x4422, 0x8421, 0x8E71, 0x9FF9,
    0x7FFE, 0x2004, 0x2244, 0x2244, 0x2244, 0x2004, 0x1008, 0x0FF0,
};
constexpr uint16_t kMarioMushroomWhite[16] = {
    0x0000, 0x0180, 0x03C0, 0x1BD8, 0x3BDC, 0x7BDE, 0x718E, 0x6006,
    0x0000, 0x1FF8, 0x1DB8, 0x1DB8, 0x1DB8, 0x1FF8, 0x0FF0, 0x0000,
};
void drawMushroomCursor(const GfxRenderer& renderer, int x, int y, int scale = 1) {
  BaseTheme::drawBitSprite(renderer, x, y, scale, kMarioMushroomBlack, nullptr, kMarioMushroomWhite, 16, 16, true);
}

const char* bookFormatBadge(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) return "EPUB";
  if (FsHelpers::hasXtcExtension(path)) return "XTC";
  if (FsHelpers::hasMarkdownExtension(path)) return "MD";
  if (FsHelpers::hasTxtExtension(path)) return "TXT";
  return "BOOK";
}
}  // namespace

void MarioTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                            const bool readerContext) const {
  if (title == nullptr && !readerContext) {
    drawTopStatusBarClock(renderer, rect.y, nullptr, false, 0);
    const int rowY = rect.y + UITheme::getTopStatusBarInset(renderer);
    drawTopStatusOwnerName(renderer, rowY, rect.x + rect.width - MarioMetrics::values.headerSidePadding, false);
    return;
  }
  LyraTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
}

void MarioTheme::drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                          const std::function<std::string(int index)>& rowTitle,
                          const std::function<std::string(int index)>& rowSubtitle,
                          const std::function<UIIcon(int index)>& rowIcon,
                          const std::function<std::string(int index)>& rowValue, bool highlightValue,
                          const std::function<bool(int index)>& rowDimmed,
                          const std::function<bool(int index)>& isHeader, int rowHeightScale,
                          bool showSelection) const {
  (void)highlightValue;
  if (itemCount <= 0) return;

  const bool hasSub = static_cast<bool>(rowSubtitle);
  const int scale = std::max(1, rowHeightScale);
  const int rowH = (hasSub ? MarioMetrics::values.listWithSubtitleRowHeight : MarioMetrics::values.listRowHeight) * scale;
  const int gap = MarioMetrics::values.listRowGap;
  const int rowStep = rowH + gap;
  const int pageItems = std::max(1, (rect.height + gap) / std::max(1, rowStep));
  const int safeSel = (selectedIndex >= 0 && selectedIndex < itemCount) ? selectedIndex : 0;
  const int pageStart = (safeSel / pageItems) * pageItems;
  const int sidePad = MarioMetrics::values.contentSidePadding;
  const int contentW = std::max(60, rect.width - sidePad * 2);
  const int titleLH = renderer.getLineHeight(UI_10_FONT_ID);
  const int subLH = renderer.getLineHeight(SMALL_FONT_ID);

  for (int i = pageStart; i < itemCount && i < pageStart + pageItems; ++i) {
    const int y = rect.y + (i - pageStart) * rowStep;
    const bool headerRow = isHeader != nullptr && isHeader(i);
    const bool isSel = showSelection && !headerRow && (i == selectedIndex);
    if (!headerRow) {
      TouchRegistry::getInstance().add(Rect{rect.x + sidePad, y, contentW, rowH}, i, TouchRegistry::Item);
    }

    if (headerRow) {
      const std::string h = renderer.truncatedText(SMALL_FONT_ID, rowTitle(i).c_str(), contentW, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, rect.x + sidePad, y + (rowH - subLH) / 2, h.c_str(), true, EpdFontFamily::BOLD);
      renderer.drawLine(rect.x + sidePad, y + rowH - 2, rect.x + sidePad + contentW, y + rowH - 2, true);
      continue;
    }

    // Spidey-style crisp outline selection (zero heavy gray fill!) + signature 16x16 Mario Level-Up Mushroom mark!
    int leftX = rect.x + sidePad + 29;
    if (isSel) {
      renderer.drawRoundedRect(rect.x + sidePad, y, contentW, rowH, 2, 8, true);
      drawMushroomCursor(renderer, rect.x + sidePad + 6, y + (rowH - 16) / 2, 1);
    }

    if (rowIcon != nullptr) {
      if (const auto* bmp = iconForName(rowIcon(i), 24)) {
        drawLucideIcon(renderer, *bmp, leftX, y + (rowH - static_cast<int>(bmp->h)) / 2);
        leftX += static_cast<int>(bmp->w) + 8;
      }
    }

    int rightLimit = rect.x + sidePad + contentW - 8;
    if (rowValue != nullptr) {
      const std::string val = rowValue(i);
      if (!val.empty()) {
        const auto vStyle = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const std::string vVis = renderer.truncatedText(UI_10_FONT_ID, val.c_str(), contentW / 2, vStyle);
        const int vw = renderer.getTextWidth(UI_10_FONT_ID, vVis.c_str(), vStyle);
        renderer.drawText(UI_10_FONT_ID, rightLimit - vw, y + (rowH - titleLH) / 2, vVis.c_str(), true, vStyle);
        rightLimit -= vw + 10;
      }
    }

    const auto style = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int availW = std::max(24, rightLimit - leftX);
    const std::string visTitle = renderer.truncatedText(UI_10_FONT_ID, rowTitle(i).c_str(), availW, style);
    const int titleY = hasSub ? (y + 6) : (y + (rowH - titleLH) / 2);
    renderer.drawText(UI_10_FONT_ID, leftX, titleY, visTitle.c_str(), true, style);

    if (hasSub) {
      const std::string sub = rowSubtitle(i);
      if (!sub.empty()) {
        const std::string visSub = renderer.truncatedText(SMALL_FONT_ID, sub.c_str(), availW);
        renderer.drawText(SMALL_FONT_ID, leftX, titleY + titleLH + 2, visSub.c_str(), true);
      }
    }
    if (rowDimmed != nullptr && rowDimmed(i) && !isSel) {
      const int tw = renderer.getTextWidth(UI_10_FONT_ID, visTitle.c_str(), style);
      for (int py = titleY; py < titleY + titleLH; ++py) {
        for (int px = leftX; px < leftX + tw; ++px) {
          if (((px + py) & 1) == 0) renderer.drawPixel(px, py, false);
        }
      }
    }
  }
}

void MarioTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                     int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                     bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                     const BookReadingStats* stats, float progressPercent,
                                     const GlobalReadingStats* globalStats, const char* currentChapterTitle) const {
  const int bookCount = std::min(static_cast<int>(recentBooks.size()), MarioMetrics::values.homeRecentBooksCount);
  const bool inDeck = (bookCount > 0 && selectorIndex >= 0 && selectorIndex < bookCount);
  int activeIdx = inDeck ? selectorIndex : (lastCardIndex >= 0 && lastCardIndex < bookCount ? lastCardIndex : 0);
  if (bookCount > 0 && activeIdx != lastCardIndex) {
    lastCardIndex = activeIdx;
    coverRendered = false;
    coverBufferStored = false;
    bufferRestored = false;
  }

  const int frameX = rect.x + 18;
  const int frameY = rect.y + 4;
  const int frameW = rect.width - 36;
  const int frameH = rect.height - 10;

  // Lower NES Mario World stage photo anchored along the bottom of the frame
  const int sceneW = CustomPhotoArt::kMarioSceneArtWidth;
  const int sceneH = CustomPhotoArt::kMarioSceneArtHeight;
  const int sceneX = frameX + (frameW - sceneW) / 2;
  const int sceneY = frameY + frameH - sceneH - 4;

  // Balanced horizontal Stage Book Info Card floating cleanly in the cloud-filled sky above the NES ground stage
  const int cardX = frameX + 18;
  const int cardW = frameW - 36;
  const int cardY = frameY + 84;
  const int cardH = std::min(226, std::max(176, (sceneY - 26) - cardY));

  // Fast path: reuse cached Mario stage framebuffer when stepping through bottom icons!
  if (bufferRestored && coverRendered && bookCount > 0) {
    TouchRegistry::getInstance().add(Rect{cardX, cardY, cardW, cardH}, activeIdx, TouchRegistry::Cover);
    renderer.drawRect(cardX, cardY, cardW, cardH, true);
    if (inDeck) {
      renderer.drawRect(cardX + 1, cardY + 1, cardW - 2, cardH - 2, true);
      renderer.drawRect(cardX + 2, cardY + 2, cardW - 4, cardH - 4, true);
    } else {
      // Clear inner focus stroke back to crisp 1px card border when focus moves to bottom menu
      renderer.drawRect(cardX + 1, cardY + 1, cardW - 2, cardH - 2, false);
      renderer.drawRect(cardX + 2, cardY + 2, cardW - 4, cardH - 4, false);
    }
    return;
  }

  renderer.fillRect(rect.x, rect.y, rect.width, rect.height, false);

  // Classic NES Top HUD Strip (no duplicate owner name — top status bar already shows owner name & clock!)
  const int hudY = frameY + 10;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const float pct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 0.0f;

  // Left: Coin icon + STAGE X/N
  BaseTheme::drawBitSprite(renderer, frameX + 14, hudY + 1, 2, kMarioCoinBlack, nullptr, kMarioCoinWhite, 6, 8, true);
  char stageBuf[20];
  if (bookCount > 0) {
    snprintf(stageBuf, sizeof(stageBuf), "x%02d/%02d", activeIdx + 1, bookCount);
  } else {
    snprintf(stageBuf, sizeof(stageBuf), "MARIO");
  }
  renderer.drawText(SMALL_FONT_ID, frameX + 30, hudY, stageBuf, true, EpdFontFamily::BOLD);

  // Center: WORLD 1-N
  char worldBuf[16];
  snprintf(worldBuf, sizeof(worldBuf), "WORLD 1-%d", activeIdx + 1);
  const int ww = renderer.getTextWidth(SMALL_FONT_ID, worldBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, frameX + (frameW - ww) / 2, hudY, worldBuf, true, EpdFontFamily::BOLD);

  // Right: CLEAR XX%
  char pctBuf[16];
  snprintf(pctBuf, sizeof(pctBuf), "CLEAR %.0f%%", pct);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, frameX + frameW - pw - 14, hudY, pctBuf, true, EpdFontFamily::BOLD);

  // Thin pixel-dashed HUD divider line
  const int hudDivY = hudY + smallLH + 6;
  for (int dx = frameX + 12; dx < frameX + frameW - 12; dx += 6) {
    renderer.fillRect(dx, hudDivY, 3, 1, true);
  }

  // Fluffy NES Pixel Clouds drifting across the upper sky above the Book Stage Card!
  BaseTheme::drawBitSprite(renderer, frameX + 20, hudDivY + 9, 3, kMarioCloudBlack, kMarioCloudGray, kMarioCloudWhite,
                           16, 9, true);
  BaseTheme::drawBitSprite(renderer, frameX + frameW / 2 - 20, hudDivY + 15, 2, kMarioCloudBlack, kMarioCloudGray,
                           kMarioCloudWhite, 16, 9, true);
  BaseTheme::drawBitSprite(renderer, frameX + frameW - 76, hudDivY + 8, 3, kMarioCloudBlack, kMarioCloudGray,
                           kMarioCloudWhite, 16, 9, true);

  // Paste the real NES Mario World scene across the lower stage (Mario, Mushroom, ? Blocks, Pipe, Trees, Flagpole, Castle)
  BaseTheme::drawMonoImageRle(renderer, sceneX, sceneY, sceneW, sceneH, CustomPhotoArt::kMarioSceneArt,
                              sizeof(CustomPhotoArt::kMarioSceneArt), true);

  // Fluffy mid-sky clouds floating above the ? blocks / Piranha Plant (clear of flagpole & castle!)
  BaseTheme::drawBitSprite(renderer, frameX + 26, cardY + cardH + 14, 2, kMarioCloudBlack, kMarioCloudGray,
                           kMarioCloudWhite, 16, 9, true);
  BaseTheme::drawBitSprite(renderer, frameX + 196, cardY + cardH + 10, 3, kMarioCloudBlack, kMarioCloudGray,
                           kMarioCloudWhite, 16, 9, true);

  // Crisp outer double frame drawn after scene so left/right scene margins clip cleanly inside the frame!
  renderer.fillRect(rect.x, frameY, frameX - rect.x, frameH, false);
  renderer.fillRect(frameX + frameW, frameY, (rect.x + rect.width) - (frameX + frameW), frameH, false);
  renderer.drawRect(frameX, frameY, frameW, frameH, true);
  renderer.drawRect(frameX + 2, frameY + 2, frameW - 4, frameH - 4, true);

  // Live Goal Flag sliding up the real NES flagpole as reading % climbs from 0% -> 100%!
  const int poleX = sceneX + 362;
  const int poleTopY = sceneY + 4;
  const int poleBotY = sceneY + sceneH - 36;
  renderer.fillRoundedRect(poleX - 5, poleTopY - 4, 11, 11, 5, Color::Black);
  renderer.fillRoundedRect(poleX - 2, poleTopY - 1, 5, 5, 2, Color::White);
  const int flagY = poleBotY - static_cast<int>((pct / 100.0f) * static_cast<float>(poleBotY - (poleTopY + 12)));
  const int fx[3] = {poleX - 2, poleX - 26, poleX - 2};
  const int fy[3] = {flagY, flagY + 9, flagY + 18};
  renderer.fillPolygon(fx, fy, 3, true);

  // Centerpiece Horizontal Retro Stage Book Card (subtle offset drop shadow + crisp white face)
  renderer.fillRect(cardX + 4, cardY + 4, cardW, cardH, true);
  renderer.fillRect(cardX, cardY, cardW, cardH, false);
  renderer.drawRect(cardX, cardY, cardW, cardH, true);
  if (inDeck) {
    renderer.drawRect(cardX + 1, cardY + 1, cardW - 2, cardH - 2, true);
    renderer.drawRect(cardX + 2, cardY + 2, cardW - 4, cardH - 4, true);
  }
  // Classic NES corner rivets inside the card
  for (int rx : {cardX + 6, cardX + cardW - 9}) {
    for (int ry : {cardY + 6, cardY + cardH - 9}) {
      renderer.fillRect(rx, ry, 3, 3, true);
    }
  }

  if (bookCount > 0) {
    const RecentBook& book = recentBooks[activeIdx];
    TouchRegistry::getInstance().add(Rect{cardX, cardY, cardW, cardH}, activeIdx, TouchRegistry::Cover);

    // Left: Crisp Book Cover fitted at exact original aspect ratio
    const int artX = cardX + 14;
    const int artY = cardY + 14;
    const int artH = cardH - 28;
    const int artW = std::min(136, (artH * 2) / 3 + 4);
    bool drewCover = false;
    const std::string thumbPath = BaseTheme::resolveBookCoverBmpPath(book, 0, MarioMetrics::values.homeCoverHeight);
    if (!thumbPath.empty()) {
      FsFile file;
      if (Storage.openFileForRead("HOME", thumbPath, file)) {
        Bitmap bitmap(file);
        if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
          drewCover = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, artX, artY, artW, artH, true, 0, false);
        }
        file.close();
      }
    }
    if (!drewCover) {
      BaseTheme::drawBookCoverJacketFallback(renderer, book, artX, artY, artW, artH, progressPercent, 4);
    }

    // Right: Rich Book Info Panel (Format/Stage pill, Title, Author, Chapter/Progress Bar & Reading Stats!)
    const int infoX = artX + artW + 14;
    const int infoW = std::max(80, (cardX + cardW - 14) - infoX);
    int iy = artY;
    const int statsY = cardY + cardH - 14 - smallLH;
    const int barY = statsY - 18;
    const int barH = 11;

    // Top mini format + status tag
    char tagBuf[32];
    snprintf(tagBuf, sizeof(tagBuf), "%s  ·  %s", bookFormatBadge(book.path),
             pct >= 99.0f ? "CLEARED" : (pct > 0.0f ? "IN PROGRESS" : "NEW STAGE"));
    const auto tagVis = renderer.truncatedText(SMALL_FONT_ID, tagBuf, infoW, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, infoX, iy, tagVis.c_str(), true, EpdFontFamily::BOLD);
    iy += smallLH + 6;

    // Bold Book Title (CJK/Myanmar-safe line height & top clearance!)
    const int titleFont = BaseTheme::bookTitleFontFor(BITTER_12_FONT_ID, book.title.c_str());
    const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
    const int titleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, book.title.c_str());
    iy += titlePad;
    const auto tLines = renderer.wrappedText(titleFont, book.title.c_str(), infoW, 2, EpdFontFamily::BOLD);
    for (const auto& l : tLines) {
      if (iy + titleLH > barY - 8) break;
      renderer.drawText(titleFont, infoX, iy, l.c_str(), true, EpdFontFamily::BOLD);
      iy += titleLH + 3;
    }

    // Italic Author (CJK/Myanmar-safe clearance above progress bar!)
    const int authPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, book.author.c_str());
    const int authLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, book.author.c_str());
    if (!book.author.empty() && iy + authPad + authLH <= barY - 8) {
      const auto aVis = renderer.truncatedText(SMALL_FONT_ID, book.author.c_str(), infoW, EpdFontFamily::ITALIC);
      renderer.drawText(SMALL_FONT_ID, infoX, iy + 2 + authPad, aVis.c_str(), true, EpdFontFamily::ITALIC);
      iy += authPad + authLH + 5;
    }

    // Optional current chapter line if space permits
    if (currentChapterTitle && currentChapterTitle[0] != '\0') {
      const int chLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, currentChapterTitle);
      if (iy + chLH <= barY - 8) {
        const auto chVis = renderer.truncatedText(SMALL_FONT_ID, currentChapterTitle, infoW);
        renderer.drawText(SMALL_FONT_ID, infoX, iy, chVis.c_str(), true);
      }
    }

    // Bottom of right info pane: Retro Segmented Progress Bar + Reading Time / Pages
    renderer.drawRect(infoX, barY, infoW, barH, true);
    const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(infoW - 4));
    if (fillW > 0) {
      renderer.fillRect(infoX + 2, barY + 2, fillW, barH - 4, true);
    }
    // Retro brick ticks along the progress bar
    for (int seg = 1; seg < 4; ++seg) {
      const int sx = infoX + (infoW * seg) / 4;
      renderer.drawLine(sx, barY + 1, sx, barY + barH - 2, sx > infoX + 2 + fillW);
    }

    char statsBuf[64];
    if (stats != nullptr && (stats->totalReadingSeconds >= 60 || stats->totalPagesTurned > 0)) {
      if (stats->totalReadingSeconds >= 3600) {
        snprintf(statsBuf, sizeof(statsBuf), "%uh %um  ·  %u pages",
                 static_cast<unsigned>(stats->totalReadingSeconds / 3600),
                 static_cast<unsigned>((stats->totalReadingSeconds % 3600) / 60),
                 static_cast<unsigned>(stats->totalPagesTurned));
      } else {
        snprintf(statsBuf, sizeof(statsBuf), "%u min  ·  %u pages",
                 static_cast<unsigned>(stats->totalReadingSeconds / 60),
                 static_cast<unsigned>(stats->totalPagesTurned));
      }
    } else if (globalStats != nullptr && globalStats->totalPagesTurned > 0) {
      snprintf(statsBuf, sizeof(statsBuf), "Press OK or Read to open");
    } else {
      snprintf(statsBuf, sizeof(statsBuf), "Press OK or Read to start");
    }
    const auto stVis = renderer.truncatedText(SMALL_FONT_ID, statsBuf, infoW, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, infoX, statsY, stVis.c_str(), true, EpdFontFamily::BOLD);

    coverBufferStored = storeCoverBuffer();
    coverRendered = coverBufferStored;
  } else {
    const char* msg = tr(STR_NO_OPEN_BOOK);
    const int mw = renderer.getTextWidth(UI_10_FONT_ID, msg, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, cardX + (cardW - mw) / 2, cardY + cardH / 2 - 10, msg, true, EpdFontFamily::BOLD);
  }
}

void MarioTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                                const std::function<const char*(int index)>& buttonLabel,
                                const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  const int labelLH = renderer.getLineHeight(UI_10_FONT_ID);
  const int iconSize = 32;
  const int sidePad = 14;
  const int usableW = std::max(80, rect.width - sidePad * 2);
  const int slotW = usableW / buttonCount;
  const int labelY = rect.y + 4;
  const int iconY = labelY + labelLH + 16;

  renderer.fillRect(rect.x, rect.y, rect.width, rect.height, false);
  const bool hasActiveMenu = (selectedIndex >= 0 && selectedIndex < buttonCount);
  if (hasActiveMenu && buttonLabel != nullptr) {
    const char* rawLbl = buttonLabel(selectedIndex);
    if (rawLbl && rawLbl[0] != '\0') {
      const std::string lbl = renderer.truncatedText(UI_10_FONT_ID, rawLbl, rect.width - 48, EpdFontFamily::BOLD);
      const int lw = renderer.getTextWidth(UI_10_FONT_ID, lbl.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, rect.x + (rect.width - lw) / 2, labelY, lbl.c_str(), true, EpdFontFamily::BOLD);
    }
  }

  for (int i = 0; i < buttonCount; ++i) {
    const int tileX = rect.x + sidePad + i * slotW;
    const int iconX = tileX + (slotW - iconSize) / 2;
    const bool isSelected = (i == selectedIndex);
    TouchRegistry::getInstance().add(Rect{tileX, rect.y, slotW, rect.height}, i, TouchRegistry::Item);

    // Crisp outline + larger 16x16 top-right Mario Level-Up Mushroom cursor (clean clearance from label & icon!)
    if (isSelected) {
      renderer.drawRoundedRect(iconX - 11, iconY - 6, iconSize + 22, iconSize + 12, 2, 8, true);
      const int mx = iconX + iconSize + 1;
      const int my = iconY - 12;
      renderer.fillRect(mx - 1, my - 1, 18, 18, false);
      drawMushroomCursor(renderer, mx, my, 1);
    }

    if (rowIcon != nullptr) {
      const UIIcon icon = rowIcon(i);
      if (icon == UIIcon::BookmarkIcon) {
        BaseTheme::drawRibbonBookmark(renderer, iconX + 8, iconY + 4, 16, 24, isSelected);
      } else if (const auto* bmp = iconForName(icon, iconSize)) {
        drawLucideIcon(renderer, *bmp, iconX, iconY, true);
      }
    }

    if (isSelected) {
      const int cx = tileX + slotW / 2;
      renderer.fillRect(cx - 14, iconY + iconSize + 10, 28, 2, true);
    }
  }
}
