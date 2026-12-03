#include "ZenTheme.h"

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
constexpr int kCardRadius = 14;
constexpr int kCoverRadius = 10;

// Bit-packed pixel-art upside-down Spidey (15x17) + mini spider badge (11x9).
constexpr int kSpideyW = 15;
constexpr int kSpideyH = 17;
constexpr uint16_t kSpideyBlack[kSpideyH] = {
    0x0080, 0x0770, 0x0948, 0x11C4, 0x1224, 0x0C18, 0x0948, 0x07F0, 0x0808,
    0x1004, 0x1774, 0x188C, 0x188C, 0x1774, 0x1004, 0x0808, 0x07F0,
};
constexpr uint16_t kSpideyGray[kSpideyH] = {
    0x0000, 0x0000, 0x0630, 0x0E38, 0x0DD8, 0x03E0, 0x06B0, 0x0000, 0x07F0,
    0x0FF8, 0x0888, 0x0000, 0x0000, 0x0888, 0x0FF8, 0x07F0, 0x0000,
};
constexpr uint16_t kSpideyWhite[kSpideyH] = {
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0770, 0x0770, 0x0000, 0x0000, 0x0000, 0x0000,
};

constexpr int kSpiderW = 11;
constexpr int kSpiderH = 9;
constexpr uint16_t kSpiderBlack[kSpiderH] = {
    0x0202, 0x0525, 0x0174, 0x06FB, 0x01FC, 0x06FB, 0x0174, 0x0525, 0x0202,
};

void drawHangingSpidey(const GfxRenderer& renderer, int anchorX, int topY, int spideyY, int scale, bool celebrate) {
  if (spideyY > topY) {
    renderer.fillRect(anchorX, topY, 2, spideyY - topY + scale, true);
  }
  const int spriteW = kSpideyW * scale;
  const int sx = anchorX - spriteW / 2;
  BaseTheme::drawBitSprite(renderer, sx, spideyY, scale, kSpideyBlack, kSpideyGray, kSpideyWhite, kSpideyW, kSpideyH,
                           true);
  if (celebrate) {
    // Tiny celebratory web-burst rays at 100% completion
    const int cy = spideyY + (kSpideyH * scale) / 2;
    renderer.drawLine(sx - 6, cy - 8, sx - 2, cy - 4, true);
    renderer.drawLine(sx + spriteW + 2, cy - 4, sx + spriteW + 6, cy - 8, true);
    renderer.drawLine(sx - 6, cy + 8, sx - 2, cy + 4, true);
    renderer.drawLine(sx + spriteW + 2, cy + 4, sx + spriteW + 6, cy + 8, true);
  }
}
}  // namespace

void ZenTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                          const bool readerContext) const {
  BaseTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
  if (title != nullptr && !readerContext && rect.width > 40) {
    const int padX = ZenMetrics::values.headerSidePadding;
    const int ruleY = rect.y + rect.height - 2;
    const int pillW = std::min(40, std::max(20, (rect.width - padX * 2) / 8));
    renderer.fillRoundedRect(rect.x + padX, ruleY - 2, pillW, 4, 2, Color::Black);
  }
}

void ZenTheme::drawTabBar(const GfxRenderer& renderer, Rect rect, const std::vector<TabInfo>& tabs,
                          const bool selected) const {
  if (tabs.empty()) return;

  // Modern segmented capsule control
  const int padX = ZenMetrics::values.contentSidePadding;
  const int barX = rect.x + padX;
  const int barW = std::max(60, rect.width - padX * 2);
  const int barH = std::max(28, rect.height - 8);
  const int barY = rect.y + (rect.height - barH) / 2;
  const int tabCount = static_cast<int>(tabs.size());

  renderer.drawRoundedRect(barX, barY, barW, barH, selected ? 2 : 1, 10, true);

  const int innerPad = 3;
  const int innerX = barX + innerPad;
  const int innerY = barY + innerPad;
  const int innerW = std::max(1, barW - innerPad * 2);
  const int innerH = std::max(1, barH - innerPad * 2);

  for (int i = 0; i < tabCount; ++i) {
    const int slotX = innerX + (i * innerW) / tabCount;
    const int nextSlotX = innerX + ((i + 1) * innerW) / tabCount;
    const int slotW = std::max(1, nextSlotX - slotX);
    TouchRegistry::getInstance().add(Rect{slotX, barY, slotW, barH}, i, TouchRegistry::Tab);

    const auto& tab = tabs[i];
    if (tab.selected) {
      renderer.fillRoundedRect(slotX, innerY, slotW, innerH, 8, Color::Black);
    }

    const auto style = tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visible = renderer.truncatedText(UI_10_FONT_ID, tab.label, std::max(12, slotW - 8), style);
    const int textW = renderer.getTextWidth(UI_10_FONT_ID, visible.c_str(), style);
    const int textH = renderer.getLineHeight(UI_10_FONT_ID);
    const int textX = slotX + (slotW - textW) / 2;
    const int textY = innerY + (innerH - textH) / 2;
    renderer.drawText(UI_10_FONT_ID, textX, textY, visible.c_str(), !tab.selected, style);
  }
}

void ZenTheme::drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                        const std::function<std::string(int index)>& rowTitle,
                        const std::function<std::string(int index)>& rowSubtitle,
                        const std::function<UIIcon(int index)>& rowIcon,
                        const std::function<std::string(int index)>& rowValue, bool highlightValue,
                        const std::function<bool(int index)>& rowDimmed,
                        const std::function<bool(int index)>& isHeader, int rowHeightScale,
                        bool showSelection) const {
  drawListWithMetrics(renderer, rect, itemCount, selectedIndex, rowTitle, rowSubtitle, rowIcon, rowValue,
                      highlightValue, rowDimmed, isHeader, ZenMetrics::values, /*invertSelectedRows=*/true,
                      rowHeightScale, showSelection);
}

void ZenTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                   int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                   bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                   const BookReadingStats* stats, float progressPercent,
                                   const GlobalReadingStats* globalStats, const char* currentChapterTitle) const {
  (void)bufferRestored;
  (void)globalStats;
  (void)currentChapterTitle;

  const int sidePad = ZenMetrics::values.contentSidePadding;
  const int cardX = rect.x + sidePad;
  const int cardW = std::max(120, rect.width - sidePad * 2);
  const int cardY = rect.y + 4;
  const int cardH = std::max(160, rect.height - 8);

  if (recentBooks.empty()) {
    renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, kCardRadius, true);
    // Spidey Tracker empty-state hero: hanging Spidey right in the center!
    const int centerX = cardX + cardW / 2;
    const int emptyScale = cardH >= 320 ? 4 : 3;
    drawHangingSpidey(renderer, centerX, cardY + 2, cardY + 64, emptyScale, false);
    BaseTheme::drawBitSprite(renderer, cardX + cardW - 36, cardY + 14, 2, kSpiderBlack, nullptr, nullptr, kSpiderW,
                             kSpiderH, true);
    const std::string title =
        renderer.truncatedText(UI_12_FONT_ID, tr(STR_NO_OPEN_BOOK), cardW - 40, EpdFontFamily::BOLD);
    const std::string hint = renderer.truncatedText(UI_10_FONT_ID, tr(STR_START_READING), cardW - 40);
    const int titleW = renderer.getTextWidth(UI_12_FONT_ID, title.c_str(), EpdFontFamily::BOLD);
    const int hintW = renderer.getTextWidth(UI_10_FONT_ID, hint.c_str());
    const int textTopY = cardY + cardH - renderer.getLineHeight(UI_12_FONT_ID) - renderer.getLineHeight(UI_10_FONT_ID) - 18;
    renderer.drawText(UI_12_FONT_ID, cardX + (cardW - titleW) / 2, textTopY, title.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, cardX + (cardW - hintW) / 2, textTopY + renderer.getLineHeight(UI_12_FONT_ID) + 4,
                      hint.c_str(), true);
    return;
  }

  TouchRegistry::getInstance().add(Rect{cardX, cardY, cardW, cardH}, 0, TouchRegistry::Cover);

  const int pad = 16;
  const int coverH = std::min(ZenMetrics::values.homeCoverHeight, cardH - pad * 2);
  int drawnCoverW = std::min((coverH * 2) / 3, (cardW * 40) / 100);
  const int coverX = cardX + pad;
  const int coverY = cardY + (cardH - coverH) / 2;
  const RecentBook& book = recentBooks[0];

  if (!coverRendered) {
    bool hasCover = false;
    const std::string coverBmpPath = BaseTheme::resolveBookCoverBmpPath(book, 0, ZenMetrics::values.homeCoverHeight);
    if (!coverBmpPath.empty()) {
      HalFile file;
      if (Storage.openFileForRead("HOME", coverBmpPath, file)) {
        Bitmap bitmap(file, true);
        if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
          const int slotW = std::min((coverH * 2) / 3, (cardW * 40) / 100);
          hasCover = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, coverX, coverY, slotW, coverH, true,
                                                        kCoverRadius, false);
          drawnCoverW = slotW;
        }
        file.close();
      }
    }

    if (!hasCover) {
      BaseTheme::drawBookCoverJacketFallback(renderer, book, coverX, coverY, drawnCoverW, coverH, progressPercent,
                                             kCoverRadius);
      renderer.drawRoundedRect(coverX, coverY, drawnCoverW, coverH, 1, kCoverRadius, true);
    }

    lastCoverWidth = drawnCoverW;
    coverBufferStored = storeCoverBuffer();
    coverRendered = coverBufferStored;
  } else if (lastCoverWidth > 0) {
    drawnCoverW = lastCoverWidth;
  }

  const bool isSelected = (selectorIndex == 0);
  // Crisp 1px hero card + Spider-Web selection cursor when hero is focused!
  renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 1, kCardRadius, true);
  if (isSelected) {
    const int wx = cardX + cardW - 22;
    const int wy = cardY + 20;
    const int wr = 11;
    renderer.drawLine(wx - wr, wy, wx + wr, wy, true);
    renderer.drawLine(wx, wy - wr, wx, wy + wr, true);
    renderer.drawLine(wx - 8, wy - 8, wx + 8, wy + 8, true);
    renderer.drawLine(wx + 8, wy - 8, wx - 8, wy + 8, true);
    for (int rr : {5, 9}) {
      const int d = (rr * 7) / 10;
      renderer.drawLine(wx, wy - rr, wx + d, wy - d, true);
      renderer.drawLine(wx + d, wy - d, wx + rr, wy, true);
      renderer.drawLine(wx + rr, wy, wx + d, wy + d, true);
      renderer.drawLine(wx + d, wy + d, wx, wy + rr, true);
      renderer.drawLine(wx, wy + rr, wx - d, wy + d, true);
      renderer.drawLine(wx - d, wy + d, wx - rr, wy, true);
      renderer.drawLine(wx - rr, wy, wx - d, wy - d, true);
      renderer.drawLine(wx - d, wy - d, wx, wy - rr, true);
    }
  }

  // Dedicated right-hand Spidey Tracker lane: upside-down Spidey rappels down his web thread with reading progress!
  const int spideyScale = cardH >= 320 ? 4 : 3;
  const int spideyLaneW = spideyScale == 4 ? 72 : 54;
  const int spideyLaneX = cardX + cardW - pad - spideyLaneW + 4;
  const int spideyAnchorX = spideyLaneX + spideyLaneW / 2;
  const int spideySpriteH = kSpideyH * spideyScale;
  const int spideyMinY = cardY + 30;
  const int spideyMaxY = std::max(spideyMinY, cardY + cardH - spideySpriteH - 18);
  const float trackPct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 32.0f;
  const int spideyY = spideyMinY + static_cast<int>(((spideyMaxY - spideyMinY) * trackPct) / 100.0f);

  // Clear Spidey lane on top of restored cover buffer and draw subtle track ticks + hanging Spidey
  renderer.fillRect(spideyLaneX, cardY + 6, spideyLaneW, cardH - 12, false);
  for (int m = 1; m <= 3; ++m) {
    const int tickY = spideyMinY + ((spideyMaxY - spideyMinY + spideySpriteH / 2) * m) / 4;
    renderer.drawLine(spideyLaneX + 2, tickY, spideyLaneX + 6, tickY, true);
  }
  if (selectorIndex == -2) {
    // Sleep Spidey mode: hanging Spidey fell straight down onto the stats box below! Leave only his dangling silk thread.
    renderer.drawLine(spideyAnchorX, cardY + 2, spideyAnchorX, cardY + cardH - 20, true);
  } else {
    drawHangingSpidey(renderer, spideyAnchorX, cardY + 2, spideyY, spideyScale, progressPercent >= 99.0f);
  }

  // Middle modern metadata column (kept cleanly clear of the right Spidey lane)
  const int textX = coverX + drawnCoverW + 16;
  const int textW = std::max(40, spideyLaneX - textX - 10);
  int y = coverY + 2;

  // Modern minimalist pill badge + mini pixel spider emblem
  const char* pill = "READING";
  const int pillH = renderer.getLineHeight(SMALL_FONT_ID) + 6;
  const int pillW = renderer.getTextWidth(SMALL_FONT_ID, pill, EpdFontFamily::BOLD) + 16;
  if (isSelected) {
    renderer.fillRoundedRect(textX, y, pillW, pillH, pillH / 2, Color::Black);
    renderer.drawText(SMALL_FONT_ID, textX + 8, y + 3, pill, false, EpdFontFamily::BOLD);
  } else {
    renderer.drawRoundedRect(textX, y, pillW, pillH, 1, pillH / 2, true);
    renderer.drawText(SMALL_FONT_ID, textX + 8, y + 3, pill, true, EpdFontFamily::BOLD);
  }
  if (textW > pillW + 30) {
    BaseTheme::drawBitSprite(renderer, textX + pillW + 10, y + (pillH - kSpiderH * 2) / 2, 2, kSpiderBlack, nullptr,
                             nullptr, kSpiderW, kSpiderH, true);
  }
  y += pillH + 12;

  // Bold clean title (CJK-safe height & strict clearance above bottom progress bar!)
  const int bottomLimit = coverY + coverH;
  const int barReserve = progressPercent >= 0.0f ? (8 + renderer.getLineHeight(SMALL_FONT_ID) + 12) : 6;
  const int textMaxBottom = bottomLimit - barReserve;

  const int titleFont = BaseTheme::bookTitleFontFor(UI_12_FONT_ID, book.title.c_str());
  const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
  y += titlePad;
  const auto titleLines = renderer.wrappedText(titleFont, book.title.c_str(), textW, 3, EpdFontFamily::BOLD);
  const int titleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, book.title.c_str());
  for (const auto& l : titleLines) {
    if (y + titleLH > textMaxBottom) break;
    renderer.drawText(titleFont, textX, y, l.c_str(), true, EpdFontFamily::BOLD);
    y += titleLH + 2;
  }

  // Subtle author line
  const int authPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, book.author.c_str());
  const int authLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, book.author.c_str());
  if (!book.author.empty() && y + authPad + authLH + 5 <= textMaxBottom) {
    y += 5 + authPad;
    const std::string author = renderer.truncatedText(SMALL_FONT_ID, book.author.c_str(), textW);
    renderer.drawText(SMALL_FONT_ID, textX, y, author.c_str(), true);
  }

  // Modern pill progress bar anchored cleanly at the bottom of the cover column
  if (progressPercent >= 0.0f) {
    const int barH = 8;
    const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
    const int labelY = bottomLimit - barH - smallH - 6;
    if (labelY >= y + 4) {
      char progBuf[16];
      snprintf(progBuf, sizeof(progBuf), "%.0f%%", progressPercent);
      renderer.drawText(SMALL_FONT_ID, textX, labelY, progBuf, true, EpdFontFamily::BOLD);

      if (stats != nullptr && stats->sessionCount > 0) {
        char durBuf[32];
        BookReadingStats::formatDuration(stats->totalReadingSeconds, durBuf, sizeof(durBuf));
        const int durW = renderer.getTextWidth(SMALL_FONT_ID, durBuf);
        const int progW = renderer.getTextWidth(SMALL_FONT_ID, progBuf, EpdFontFamily::BOLD);
        if (durW + progW + 10 <= textW) {
          renderer.drawText(SMALL_FONT_ID, textX + textW - durW, labelY, durBuf, true);
        }
      }

      const int barY = bottomLimit - barH;
      renderer.drawRoundedRect(textX, barY, textW, barH, 1, 4, true);
      const int fillW = std::clamp(static_cast<int>((progressPercent / 100.0f) * textW), 0, textW);
      if (fillW >= 6) {
        renderer.fillRoundedRect(textX, barY, fillW, barH, 4, Color::Black);
      } else if (fillW > 0) {
        renderer.fillRect(textX + 1, barY + 1, fillW, barH - 2, true);
      }
    }
  }
}

void ZenTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                              const std::function<const char*(int index)>& buttonLabel,
                              const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  // Modern 2-column tactile widget grid (fits all Home shortcuts cleanly on one page)
  constexpr int kCols = 2;
  const int sidePad = ZenMetrics::values.contentSidePadding;
  const int gap = ZenMetrics::values.menuSpacing;
  const int gridW = std::max(80, rect.width - sidePad * 2);
  const int totalRows = (buttonCount + kCols - 1) / kCols;
  const int maxRowH = std::max(54, (rect.height - gap * std::max(0, totalRows - 1)) / std::max(1, totalRows));
  const int tileH = std::min(ZenMetrics::values.menuRowHeight, maxRowH);
  const int tileW = (gridW - gap) / kCols;

  for (int i = 0; i < buttonCount; ++i) {
    const int r = i / kCols;
    const int c = i % kCols;
    const bool isSoloLast = (i == buttonCount - 1) && (c == 0);
    const int w = isSoloLast ? gridW : tileW;
    const int x = rect.x + sidePad + c * (tileW + gap);
    const int y = rect.y + r * (tileH + gap);
    if (y + tileH > rect.y + rect.height + 4) break;

    const bool isSelected = (i == selectedIndex);
    TouchRegistry::getInstance().add(Rect{x, y, w, tileH}, i, TouchRegistry::Item);

    // Spidey selection cursor: crisp Spider-Web icon in top-right (zero box fill!) + bold text
    renderer.drawRoundedRect(x, y, w, tileH, 1, kCardRadius, true);
    if (isSelected) {
      // Draw crisp radial 18x18 spider-web cursor in top-right corner of selected widget tile!
      const int wx = x + w - 20;
      const int wy = y + 18;
      const int wr = 11;
      renderer.drawLine(wx - wr, wy, wx + wr, wy, true);
      renderer.drawLine(wx, wy - wr, wx, wy + wr, true);
      renderer.drawLine(wx - 8, wy - 8, wx + 8, wy + 8, true);
      renderer.drawLine(wx + 8, wy - 8, wx - 8, wy + 8, true);
      // Concentric octagon web rings
      for (int rr : {5, 9}) {
        const int d = (rr * 7) / 10;
        renderer.drawLine(wx, wy - rr, wx + d, wy - d, true);
        renderer.drawLine(wx + d, wy - d, wx + rr, wy, true);
        renderer.drawLine(wx + rr, wy, wx + d, wy + d, true);
        renderer.drawLine(wx + d, wy + d, wx, wy + rr, true);
        renderer.drawLine(wx, wy + rr, wx - d, wy + d, true);
        renderer.drawLine(wx - d, wy + d, wx - rr, wy, true);
        renderer.drawLine(wx - rr, wy, wx - d, wy - d, true);
        renderer.drawLine(wx - d, wy - d, wx, wy - rr, true);
      }
    }

    const int padX = 14;
    const int labelH = renderer.getLineHeight(UI_10_FONT_ID);
    const bool compactHorizontal = isSoloLast || tileH < 72;

    if (compactHorizontal) {
      int tx = x + padX;
      if (rowIcon != nullptr) {
        const UIIcon icon = rowIcon(i);
        if (icon == UIIcon::BookmarkIcon) {
          BaseTheme::drawRibbonBookmark(renderer, tx + 6, y + (tileH - 20) / 2, 14, 20);
          tx += 32 + 12;
        } else if (const auto* bmp = iconForName(icon, 32)) {
          drawLucideIcon(renderer, *bmp, tx, y + (tileH - static_cast<int>(bmp->h)) / 2);
          tx += static_cast<int>(bmp->w) + 12;
        }
      }
      const char* label = buttonLabel ? buttonLabel(i) : "";
      if (!label) label = "";
      const auto style = isSelected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string visible = renderer.truncatedText(UI_10_FONT_ID, label, std::max(24, x + w - tx - 24), style);
      renderer.drawText(UI_10_FONT_ID, tx, y + (tileH - labelH) / 2, visible.c_str(), true, style);
    } else {
      // Modern stacked widget tile: crisp 32px icon top-left, clean label bottom-left
      const int iconY = y + 12;
      if (rowIcon != nullptr) {
        const UIIcon icon = rowIcon(i);
        if (icon == UIIcon::BookmarkIcon) {
          BaseTheme::drawRibbonBookmark(renderer, x + padX + 4, iconY + 4, 14, 22);
        } else if (const auto* bmp = iconForName(icon, 32)) {
          drawLucideIcon(renderer, *bmp, x + padX, iconY);
        }
      }

      const char* label = buttonLabel ? buttonLabel(i) : "";
      if (!label) label = "";
      const auto style = isSelected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string visible = renderer.truncatedText(UI_10_FONT_ID, label, std::max(24, w - padX * 2), style);
      renderer.drawText(UI_10_FONT_ID, x + padX, y + tileH - labelH - 12, visible.c_str(), true, style);
    }
  }
}
