#include "BookTheme.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "RecentBooksStore.h"
#include "activities/reader/BookReadingStats.h"
#include "components/TouchRegistry.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"

namespace {
constexpr int kShelfCols = 3;
constexpr int kShelfRows = 2;

void drawDoubleBookRule(const GfxRenderer& renderer, int x, int y, int width) {
  if (width <= 0) return;
  renderer.fillRect(x, y, width, 2, true);
  renderer.fillRect(x, y + 4, width, 1, true);
}

void drawBookmarkRibbon(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int notch = std::max(4, w / 2);
  const int cx = x + w / 2;
  const int polyX[5] = {x, x + w, x + w, cx, x};
  const int polyY[5] = {y, y, y + h, y + h - notch, y + h};
  renderer.fillPolygon(polyX, polyY, 5, true);
}
}  // namespace

void BookTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                           const bool readerContext) const {
  BaseTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
  if (title != nullptr && !readerContext && rect.width > 40) {
    const int padX = BookMetrics::values.headerSidePadding;
    const int ruleY = rect.y + rect.height - 6;
    drawDoubleBookRule(renderer, rect.x + padX, ruleY, rect.width - padX * 2);
  }
}

void BookTheme::drawTabBar(const GfxRenderer& renderer, Rect rect, const std::vector<TabInfo>& tabs,
                           const bool selected) const {
  if (tabs.empty()) return;

  const int tabCount = static_cast<int>(tabs.size());
  const int padX = BookMetrics::values.contentSidePadding;
  const int innerX = rect.x + padX;
  const int innerW = std::max(1, rect.width - padX * 2);
  renderer.fillRect(innerX, rect.y, innerW, 1, true);
  const int bottomY = rect.y + rect.height - 1;
  renderer.fillRect(innerX, bottomY, innerW, 1, true);

  for (int i = 0; i < tabCount; ++i) {
    const int slotX = innerX + (i * innerW) / tabCount;
    const int nextSlotX = innerX + ((i + 1) * innerW) / tabCount;
    const int slotW = std::max(1, nextSlotX - slotX);
    TouchRegistry::getInstance().add(Rect{slotX, rect.y, slotW, rect.height}, i, TouchRegistry::Tab);

    const auto& tab = tabs[i];
    const auto style = tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visible = renderer.truncatedText(BITTER_10_FONT_ID, tab.label, std::max(12, slotW - 8), style);
    const int textW = renderer.getTextWidth(BITTER_10_FONT_ID, visible.c_str(), style);
    const int textH = renderer.getLineHeight(BITTER_10_FONT_ID);
    const int textX = slotX + (slotW - textW) / 2;
    const int textY = rect.y + (rect.height - 3 - textH) / 2;
    renderer.drawText(BITTER_10_FONT_ID, textX, textY, visible.c_str(), true, style);

    if (tab.selected) {
      const int barW = std::min(slotW - 6, std::max(textW + 12, 24));
      const int barX = slotX + (slotW - barW) / 2;
      const int barH = selected ? 3 : 2;
      renderer.fillRect(barX, bottomY - barH, barW, barH, true);
    }
  }
}

void BookTheme::drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                         const std::function<std::string(int index)>& rowTitle,
                         const std::function<std::string(int index)>& rowSubtitle,
                         const std::function<UIIcon(int index)>& rowIcon,
                         const std::function<std::string(int index)>& rowValue, bool highlightValue,
                         const std::function<bool(int index)>& rowDimmed,
                         const std::function<bool(int index)>& isHeader, int rowHeightScale,
                         bool showSelection) const {
  drawListWithMetrics(renderer, rect, itemCount, selectedIndex, rowTitle, rowSubtitle, rowIcon, rowValue,
                      highlightValue, rowDimmed, isHeader, BookMetrics::values, /*invertSelectedRows=*/true,
                      rowHeightScale, showSelection);
}

void BookTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                    int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                    bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                    const BookReadingStats* stats, float progressPercent,
                                    const GlobalReadingStats* globalStats, const char* currentChapterTitle) const {
  (void)bufferRestored;
  (void)stats;
  (void)progressPercent;
  (void)globalStats;
  (void)currentChapterTitle;

  const int sidePad = BookMetrics::values.contentSidePadding;
  const int shelfX = rect.x + sidePad;
  const int shelfW = std::max(120, rect.width - sidePad * 2);

  if (recentBooks.empty()) {
    const int cardH = std::min(rect.height - 16, 200);
    const int cardY = rect.y + (rect.height - cardH) / 2;
    renderer.drawRoundedRect(shelfX, cardY, shelfW, cardH, 2, 10, true);
    const std::string title =
        renderer.truncatedText(BITTER_14_FONT_ID, tr(STR_NO_OPEN_BOOK), shelfW - 32, EpdFontFamily::BOLD);
    const std::string hint = renderer.truncatedText(BITTER_10_FONT_ID, tr(STR_START_READING), shelfW - 32);
    const int titleW = renderer.getTextWidth(BITTER_14_FONT_ID, title.c_str(), EpdFontFamily::BOLD);
    const int hintW = renderer.getTextWidth(BITTER_10_FONT_ID, hint.c_str());
    const int midY = cardY + cardH / 2;
    renderer.drawText(BITTER_14_FONT_ID, shelfX + (shelfW - titleW) / 2,
                      midY - renderer.getLineHeight(BITTER_14_FONT_ID) - 4, title.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(BITTER_10_FONT_ID, shelfX + (shelfW - hintW) / 2, midY + 4, hint.c_str(), true);
    return;
  }

  // Spacious, airy 2-row x 3-column bookshelf (6 books) + deeper live book info bar clearly separated below!
  const int visibleCount = std::min(static_cast<int>(recentBooks.size()), BookMetrics::values.homeRecentBooksCount);
  const int colGap = 22;
  const int slotW = (shelfW - colGap * (kShelfCols - 1)) / kShelfCols;
  const int infoGapAbove = 20;
  const int infoStripH = 68;
  const int shelfRowH = (rect.height - infoStripH - infoGapAbove) / kShelfRows;
  const int titleFontH = renderer.getLineHeight(SMALL_FONT_ID);
  const int coverTopPad = 35;
  const int coverH =
      std::min(BookMetrics::values.homeCoverHeight, std::max(88, shelfRowH - 42 - coverTopPad - 10));
  const int coverW = std::min(slotW - 6, (coverH * 2) / 3);
  constexpr int kBookRadius = 6;

  auto slotOrigin = [&](int idx, int& outTileX, int& outTileY, int& outCoverX, int& outCoverY) {
    const int r = idx / kShelfCols;
    const int c = idx % kShelfCols;
    outTileX = shelfX + c * (slotW + colGap);
    outTileY = rect.y + r * shelfRowH;
    outCoverX = outTileX + (slotW - coverW) / 2;
    outCoverY = outTileY + coverTopPad;
  };

  // Static pass: draw the 6 clean book cards and crisp double-rule shelf ledges once.
  if (!coverRendered) {
    for (int r = 0; r < kShelfRows; ++r) {
      const int shelfLineY = rect.y + r * shelfRowH + coverTopPad + coverH + 6;
      renderer.fillRect(shelfX + 2, shelfLineY, shelfW - 4, 2, true);
      renderer.drawLine(shelfX + 6, shelfLineY + 3, shelfX + shelfW - 6, shelfLineY + 3, true);
    }

    for (int i = 0; i < visibleCount; ++i) {
      int tileX = 0, tileY = 0, cx = 0, cy = 0;
      slotOrigin(i, tileX, tileY, cx, cy);
      const RecentBook& book = recentBooks[i];

      bool hasCover = false;
      const std::string coverBmpPath =
          BaseTheme::resolveBookCoverBmpPath(book, 0, BookMetrics::values.homeCoverHeight);
      if (!coverBmpPath.empty()) {
        HalFile file;
        if (Storage.openFileForRead("HOME", coverBmpPath, file)) {
          Bitmap bitmap(file);
          if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
            renderer.fillRoundedRect(cx, cy, coverW, coverH, kBookRadius, Color::White);
            hasCover = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, cx + 1, cy + 1, coverW - 2, coverH - 2,
                                                          false, kBookRadius, false);
          }
          file.close();
        }
      }

      if (!hasCover) {
        BaseTheme::drawBookCoverJacketFallback(renderer, book, cx, cy, coverW, coverH, -1.0f, kBookRadius);
      }

      // Single crisp 1px rounded outline around each book
      renderer.drawRoundedRect(cx, cy, coverW, coverH, 1, kBookRadius, true);
    }

    coverBufferStored = storeCoverBuffer();
    coverRendered = coverBufferStored;
  }

  // Dynamic pass: moving shelf cat perched on whichever book is currently active + focus ring + title.
  const int catBookIdx = (selectorIndex >= 0 && selectorIndex < visibleCount) ? selectorIndex : 0;
  for (int i = 0; i < visibleCount; ++i) {
    int tileX = 0, tileY = 0, cx = 0, cy = 0;
    slotOrigin(i, tileX, tileY, cx, cy);
    TouchRegistry::getInstance().add(Rect{tileX, tileY, slotW, shelfRowH}, i, TouchRegistry::Cover);

    const bool isSelected = (selectorIndex == i);
    const auto nameStyle = isSelected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visibleName =
        renderer.truncatedText(SMALL_FONT_ID, recentBooks[i].title.c_str(), std::max(24, slotW - 4), nameStyle);
    const int topPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, visibleName.c_str());
    const int effNameH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, visibleName.c_str());
    // Place title safely below the shelf double-rule (+11px + CJK/Myanmar top pad) so tall glyphs NEVER touch the shelf!
    const int nameY = cy + coverH + 12 + topPad;

    renderer.fillRect(tileX, cy + coverH + 10, slotW, topPad + effNameH + 6, false);

    if (isSelected) {
      // Crisp 2px outer focus ring on the active book (no bookmark ribbon — keep only the bigger shelf cat!)
      renderer.drawRoundedRect(cx - 4, cy - 4, coverW + 8, coverH + 8, 2, kBookRadius + 3, true);
    }

    // Book theme special: larger cozy pixel cat (36x30) perched on whichever book is currently focused!
    if (i == catBookIdx) {
      constexpr uint16_t kCatBlack[10] = {0x0440, 0x07C0, 0x0540, 0x07C0, 0x03E2,
                                          0x03F9, 0x07F9, 0x07FD, 0x07FE, 0x03FC};
      constexpr uint16_t kCatWhite[10] = {0x0000, 0x0000, 0x0280, 0x0000, 0x0000,
                                          0x0000, 0x0000, 0x0000, 0x0000, 0x0000};
      const int catX = cx + 8;
      const int catY = cy - (isSelected ? 34 : 30);
      renderer.fillRect(catX - 1, catY - 1, 38, 31, false);
      BaseTheme::drawBitSprite(renderer, catX, catY, 3, kCatBlack, nullptr, kCatWhite, 12, 10, true);
    }

    const int nameW = renderer.getTextWidth(SMALL_FONT_ID, visibleName.c_str(), nameStyle);
    const int nameX = tileX + (slotW - nameW) / 2;
    renderer.drawText(SMALL_FONT_ID, nameX, nameY, visibleName.c_str(), true, nameStyle);

    if (isSelected) {
      // Clean editorial 2px underline safely below Latin, Myanmar, AND Japanese glyphs!
      const int barW = std::min(slotW - 12, std::max(24, nameW));
      const int underY = nameY + renderer.getLineHeight(SMALL_FONT_ID) +
                         (BaseTheme::containsCjkText(visibleName.c_str()) ||
                                  BaseTheme::containsMyanmarText(visibleName.c_str())
                              ? 4
                              : 2);
      renderer.fillRect(tileX + (slotW - barW) / 2, underY, barW, 2, true);
    }
  }

  // Deeper tactile Book Info Bar clearly separated beneath the 2 shelves (Japanese/Myanmar/English-safe padding!)
  if (catBookIdx >= 0 && catBookIdx < visibleCount) {
    const RecentBook& active = recentBooks[catBookIdx];
    const int stripY = rect.y + rect.height - infoStripH;
    const int stripH = infoStripH - 3;
    const int cardW = shelfW - 3;
    renderer.fillRect(shelfX, stripY - 4, shelfW + 4, infoStripH + 4, false);
    renderer.fillRoundedRect(shelfX + 3, stripY + 3, cardW, stripH, 12, Color::Black);
    renderer.fillRoundedRect(shelfX, stripY, cardW, stripH, 12, Color::LightGray);
    renderer.drawRoundedRect(shelfX, stripY, cardW, stripH, 2, 12, true);

    // Use UI_10_FONT_ID + cjkTopPad so Japanese/Myanmar titles NEVER poke into the top border!
    const int barTitleFont = BaseTheme::bookTitleFontFor(UI_10_FONT_ID, active.title.c_str());
    const std::string titleVis =
        renderer.truncatedText(barTitleFont, active.title.c_str(), cardW - 28, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(barTitleFont, titleVis.c_str(), EpdFontFamily::BOLD);
    const int titleTopPad = BaseTheme::cjkTopPad(renderer, barTitleFont, titleVis.c_str());
    const int line1Y = stripY + 6 + titleTopPad;
    renderer.drawText(barTitleFont, shelfX + (cardW - tw) / 2, line1Y, titleVis.c_str(), true, EpdFontFamily::BOLD);

    const float pct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 0.0f;
    char infoBuf[96];
    if (stats != nullptr && (stats->totalReadingSeconds >= 60 || stats->totalPagesTurned > 0)) {
      if (!active.author.empty()) {
        snprintf(infoBuf, sizeof(infoBuf), "%s  ·  %.0f%%  ·  %um  ·  %up", active.author.c_str(), pct,
                 static_cast<unsigned>(stats->totalReadingSeconds / 60),
                 static_cast<unsigned>(stats->totalPagesTurned));
      } else {
        snprintf(infoBuf, sizeof(infoBuf), "%.0f%%  ·  %u min  ·  %u pages", pct,
                 static_cast<unsigned>(stats->totalReadingSeconds / 60),
                 static_cast<unsigned>(stats->totalPagesTurned));
      }
    } else if (!active.author.empty()) {
      snprintf(infoBuf, sizeof(infoBuf), "%s  ·  %.0f%% complete", active.author.c_str(), pct);
    } else {
      snprintf(infoBuf, sizeof(infoBuf), "Book %d/%d  ·  %.0f%% complete", catBookIdx + 1, visibleCount, pct);
    }
    const auto vis = renderer.truncatedText(SMALL_FONT_ID, infoBuf, cardW - 28, EpdFontFamily::REGULAR);
    const int vw = renderer.getTextWidth(SMALL_FONT_ID, vis.c_str(), EpdFontFamily::REGULAR);
    const int infoTopPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, vis.c_str());
    const int line2Y = std::min(stripY + stripH - titleFontH - 5,
                                std::max(line1Y + renderer.getLineHeight(barTitleFont) + 6 + infoTopPad / 2,
                                         stripY + stripH - titleFontH - 7));
    renderer.drawText(SMALL_FONT_ID, shelfX + (cardW - vw) / 2, line2Y, vis.c_str(), true, EpdFontFamily::REGULAR);
  }
}

void BookTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                               const std::function<const char*(int index)>& buttonLabel,
                               const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  // All Home options fit cleanly on ONE page in a crisp minimalist 2-column grid anchored comfortably near the bottom!
  constexpr int kCols = 2;
  const int sidePad = BookMetrics::values.contentSidePadding;
  const int gap = BookMetrics::values.menuSpacing;
  const int gridW = std::max(80, rect.width - sidePad * 2);
  const int totalRows = (buttonCount + kCols - 1) / kCols;
  const int bottomMargin = 20;
  const int maxRowH =
      std::max(44, (rect.height - bottomMargin - gap * std::max(0, totalRows - 1)) / std::max(1, totalRows));
  const int tileH = std::min(BookMetrics::values.menuRowHeight, maxRowH);
  const int tileW = (gridW - gap) / kCols;
  const int labelH = renderer.getLineHeight(UI_10_FONT_ID);
  const int totalGridH = totalRows * tileH + std::max(0, totalRows - 1) * gap;
  const int startY = rect.y + std::max(0, rect.height - totalGridH - bottomMargin);

  for (int i = 0; i < buttonCount; ++i) {
    const int r = i / kCols;
    const int c = i % kCols;
    const bool isSoloLast = (i == buttonCount - 1) && (c == 0);
    const int w = isSoloLast ? gridW : tileW;
    const int x = rect.x + sidePad + c * (tileW + gap);
    const int y = startY + r * (tileH + gap);
    if (y + tileH > rect.y + rect.height + 2) break;

    const bool isSelected = (i == selectedIndex);
    TouchRegistry::getInstance().add(Rect{x, y, w, tileH}, i, TouchRegistry::Item);

    if (isSelected) {
      renderer.fillRoundedRect(x, y, w, tileH, 8, Color::LightGray);
      renderer.drawRoundedRect(x, y, w, tileH, 2, 8, true);
      renderer.fillRect(x + 12, y + tileH - 4, w - 24, 2, true);
    } else {
      renderer.drawRoundedRect(x, y, w, tileH, 1, 8, true);
    }

    int tx = x + 12;
    if (rowIcon != nullptr) {
      const UIIcon icon = rowIcon(i);
      if (icon == UIIcon::BookmarkIcon) {
        drawBookmarkRibbon(renderer, tx + 4, y + (tileH - 20) / 2, 12, 20);
        tx += 28;
      } else if (const auto* bmp = iconForName(icon, 32)) {
        drawLucideIcon(renderer, *bmp, tx, y + (tileH - static_cast<int>(bmp->h)) / 2);
        tx += static_cast<int>(bmp->w) + 10;
      }
    }

    const char* label = buttonLabel ? buttonLabel(i) : "";
    if (!label) label = "";
    const auto style = isSelected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visible = renderer.truncatedText(UI_10_FONT_ID, label, std::max(24, x + w - tx - 10), style);
    renderer.drawText(UI_10_FONT_ID, tx, y + (tileH - labelH) / 2, visible.c_str(), true, style);
  }
}
