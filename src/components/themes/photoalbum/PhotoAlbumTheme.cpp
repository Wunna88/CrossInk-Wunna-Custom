#include "PhotoAlbumTheme.h"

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
void drawPhotoCornerMount(const GfxRenderer& renderer, int x, int y, int dx, int dy) {
  // Classic triangular scrapbook photo-corner mount (14x14)
  const int px[3] = {x, x + dx * 14, x};
  const int py[3] = {y, y, y + dy * 14};
  renderer.fillPolygon(px, py, 3, true);
}
}  // namespace

void PhotoAlbumTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                                 const bool readerContext) const {
  if (title == nullptr && !readerContext) {
    drawTopStatusBarClock(renderer, rect.y, nullptr, false, 0);
    const int rowY = rect.y + UITheme::getTopStatusBarInset(renderer);
    drawTopStatusOwnerName(renderer, rowY, rect.x + rect.width - PhotoAlbumMetrics::values.headerSidePadding, false);
    return;
  }
  LyraTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
}

void PhotoAlbumTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                          int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                          bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                          const BookReadingStats* stats, float progressPercent,
                                          const GlobalReadingStats* globalStats,
                                          const char* currentChapterTitle) const {
  (void)globalStats;
  (void)currentChapterTitle;

  const int bookCount = std::min(static_cast<int>(recentBooks.size()), PhotoAlbumMetrics::values.homeRecentBooksCount);
  const bool inDeck = (bookCount > 0 && selectorIndex >= 0 && selectorIndex < bookCount);
  const int activeIdx = inDeck ? selectorIndex : (lastCardIndex >= 0 && lastCardIndex < bookCount ? lastCardIndex : 0);
  if (bookCount > 0 && activeIdx != lastCardIndex) {
    lastCardIndex = activeIdx;
    coverRendered = false;
    coverBufferStored = false;
    bufferRestored = false;
  }

  // Exact 1:1 3-tier zigzag accordion spread from the Photo Album Sleep Screen, scaled cleanly above the bottom menu!
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  constexpr int kTiers = 3;
  const int noteH = 74;
  const int topPad = 8;
  const int tierGap = 12;
  const int accTopY = rect.y + topPad;
  const int noteY = rect.y + rect.height - noteH - 6;
  const int accAvailH = std::max(270, (noteY - 12) - accTopY);
  const int tierH = (accAvailH - tierGap * (kTiers - 1)) / kTiers;
  const int tierW = std::min(418, rect.width - 56);
  const int tierXPos[kTiers] = {rect.x + 16, rect.x + rect.width - tierW - 16, rect.x + 16};
  const int padIn = 8;
  const int panelW = (tierW - padIn * 4) / 2;
  const int panelH = tierH - padIn * 2;

  // Compute tile rects up front so TouchRegistry & focus outline work identically on fast-path restore.
  Rect tileRects[6];
  for (int i = 0; i < 6; ++i) {
    const int t = i / 2;
    const int col = i % 2;
    const int tx = tierXPos[t];
    const int ty = accTopY + t * (tierH + tierGap);
    const int midX = tx + tierW / 2;
    const int px = (col == 0) ? (tx + padIn) : (midX + padIn);
    tileRects[i] = Rect{px, ty + padIn, panelW, panelH};
  }

  // Fast path: reuse cached accordion framebuffer when navigating bottom menu icons!
  if (bufferRestored && coverRendered && bookCount > 0) {
    for (int i = 0; i < bookCount; ++i) {
      TouchRegistry::getInstance().add(tileRects[i], i, TouchRegistry::Cover);
    }
    const Rect& ar = tileRects[activeIdx];
    renderer.drawRect(ar.x - 3, ar.y - 3, ar.width + 6, ar.height + 6, inDeck);
    renderer.drawRect(ar.x - 2, ar.y - 2, ar.width + 4, ar.height + 4, inDeck);
    return;
  }

  // Soft LightGray gallery tabletop backdrop (exact match to Sleep Photo Album!)
  renderer.fillRectDither(rect.x, rect.y, rect.width, rect.height, Color::LightGray);

  // 3D diagonal paper-fold creases connecting consecutive zigzag tiers (exact match to Sleep Photo Album!)
  for (int t = 0; t < kTiers - 1; ++t) {
    const int yTop = accTopY + t * (tierH + tierGap) + tierH;
    const int yBot = accTopY + (t + 1) * (tierH + tierGap);
    const int x0 = tierXPos[t];
    const int x1 = tierXPos[t + 1];
    const int px[4] = {x0 + 10, x0 + tierW - 10, x1 + tierW - 10, x1 + 10};
    const int py[4] = {yTop, yTop, yBot, yBot};
    renderer.fillPolygon(px, py, 4, true);
    const int inx[4] = {x0 + 14, x0 + tierW - 14, x1 + tierW - 14, x1 + 14};
    const int iny[4] = {yTop + 2, yTop + 2, yBot - 2, yBot - 2};
    renderer.fillPolygon(inx, iny, 4, false);
    for (int fx = std::min(x0, x1) + 22; fx < std::max(x0, x1) + tierW - 22; fx += 10) {
      renderer.drawLine(fx, yTop + 2, fx + (x1 > x0 ? 12 : -12), yBot - 2, true);
    }
  }

  // Draw the 3 stepped zigzag accordion cardstock tiers (2 panels per tier!)
  for (int t = 0; t < kTiers; ++t) {
    const int tx = tierXPos[t];
    const int ty = accTopY + t * (tierH + tierGap);
    renderer.fillRect(tx + 4, ty + 4, tierW, tierH, true);
    renderer.fillRect(tx, ty, tierW, tierH, false);
    renderer.drawRect(tx, ty, tierW, tierH, true);
    renderer.drawRect(tx + 1, ty + 1, tierW - 2, tierH - 2, true);

    const int midX = tx + tierW / 2;
    for (int cy = ty + 6; cy < ty + tierH - 6; cy += 6) {
      renderer.drawLine(midX, cy, midX, cy + 3, true);
    }

    for (int col = 0; col < 2; ++col) {
      const int idx = t * 2 + col;
      const Rect& tr = tileRects[idx];
      const bool hasBook = (idx < bookCount);
      const bool isActive = (hasBook && idx == activeIdx);

      if (hasBook) {
        TouchRegistry::getInstance().add(tr, idx, TouchRegistry::Cover);
        const RecentBook& book = recentBooks[idx];
        bool drewCover = false;
        const std::string thumbPath = BaseTheme::resolveBookCoverBmpPath(book, tr.width, tr.height);
        if (!thumbPath.empty()) {
          FsFile file;
          if (Storage.openFileForRead("HOME", thumbPath, file)) {
            Bitmap bitmap(file, true);
            if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
              if (bitmap.getWidth() < tr.width || bitmap.getHeight() < tr.height) {
                renderer.fillRectDither(tr.x, tr.y, tr.width, tr.height, Color::LightGray);
                drewCover = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, tr.x + 3, tr.y + 3,
                                                               std::max(1, tr.width - 6), std::max(1, tr.height - 6),
                                                               true, 0, false);
              } else {
                const float srcR = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
                const float dstR = static_cast<float>(tr.width) / static_cast<float>(tr.height);
                float cropX = 0.0f, cropY = 0.0f;
                if (srcR > dstR) cropX = std::max(0.0f, 1.0f - (dstR / srcR));
                else if (srcR < dstR) cropY = std::max(0.0f, 1.0f - (srcR / dstR));
                renderer.fillRect(tr.x, tr.y, tr.width, tr.height, false);
                drewCover =
                    BaseTheme::drawBitmapBwDithered(renderer, bitmap, tr.x, tr.y, tr.width, tr.height, cropX, cropY);
              }
            }
            file.close();
          }
        }
        if (!drewCover) {
          BaseTheme::drawBookCoverJacketFallback(renderer, book, tr.x, tr.y, tr.width, tr.height,
                                                 isActive ? progressPercent : -1.0f, 0);
        }
        renderer.drawRect(tr.x, tr.y, tr.width, tr.height, true);

        if (isActive) {
          drawPhotoCornerMount(renderer, tr.x - 1, tr.y - 1, 1, 1);
          drawPhotoCornerMount(renderer, tr.x + tr.width, tr.y - 1, -1, 1);
          drawPhotoCornerMount(renderer, tr.x - 1, tr.y + tr.height, 1, -1);
          drawPhotoCornerMount(renderer, tr.x + tr.width, tr.y + tr.height, -1, -1);
          if (inDeck) {
            renderer.drawRect(tr.x - 3, tr.y - 3, tr.width + 6, tr.height + 6, true);
            renderer.drawRect(tr.x - 2, tr.y - 2, tr.width + 4, tr.height + 4, true);
          }
        }
      } else {
        renderer.fillRectDither(tr.x, tr.y, tr.width, tr.height, Color::LightGray);
        renderer.drawRect(tr.x, tr.y, tr.width, tr.height, true);
        const char* slotTxt = (idx == 0) ? tr(STR_NO_OPEN_BOOK) : "PHOTO";
        const int sw = renderer.getTextWidth(SMALL_FONT_ID, slotTxt, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, tr.x + (tr.width - sw) / 2, tr.y + (tr.height - smallLH) / 2, slotTxt, true,
                          EpdFontFamily::BOLD);
      }
    }
  }

  // Bottom Scrapbook Memory Note & Reading Progress Card (exact match to Sleep Photo Album!)
  const int noteX = rect.x + 18;
  const int noteW = rect.width - 36;
  renderer.fillRoundedRect(noteX + 4, noteY + 4, noteW, noteH, 12, Color::Black);
  renderer.fillRoundedRect(noteX, noteY, noteW, noteH, 12, Color::White);
  renderer.drawRoundedRect(noteX, noteY, noteW, noteH, 2, 12, true);

  if (bookCount > 0) {
    const RecentBook& book = recentBooks[activeIdx];
    const int titleFont = BaseTheme::bookTitleFontFor(UI_10_FONT_ID, book.title.c_str());
    const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
    const auto titleVis = renderer.truncatedText(titleFont, book.title.c_str(), noteW - 28, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(titleFont, titleVis.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(titleFont, noteX + (noteW - tw) / 2, noteY + 9 + titlePad, titleVis.c_str(), true,
                      EpdFontFamily::BOLD);

    const int divY = noteY + 38;
    for (int dx = noteX + 18; dx < noteX + noteW - 18; dx += 6) {
      renderer.drawLine(dx, divY, dx + 3, divY, true);
    }

    const float pct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 0.0f;
    char statBuf[64];
    if (stats != nullptr && (stats->totalReadingSeconds >= 60 || stats->totalPagesTurned > 0)) {
      snprintf(statBuf, sizeof(statBuf), "%.0f%%  ·  %um  ·  %up  ·  %d/%d", pct,
               static_cast<unsigned>(stats->totalReadingSeconds / 60), static_cast<unsigned>(stats->totalPagesTurned),
               activeIdx + 1, bookCount);
    } else {
      snprintf(statBuf, sizeof(statBuf), "%s  ·  %.0f%%  ·  %d/%d",
               book.author.empty() ? "Photo Album" : book.author.c_str(), pct, activeIdx + 1, bookCount);
    }
    const auto stVis = renderer.truncatedText(SMALL_FONT_ID, statBuf, noteW - 28, EpdFontFamily::BOLD);
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, stVis.c_str(), EpdFontFamily::BOLD);
    const int sPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, stVis.c_str());
    renderer.drawText(SMALL_FONT_ID, noteX + (noteW - sw) / 2, divY + 8 + sPad, stVis.c_str(), true,
                      EpdFontFamily::BOLD);

    if (!coverRendered) {
      coverBufferStored = storeCoverBuffer();
      coverRendered = coverBufferStored;
    }
  } else {
    const char* msg = tr(STR_NO_OPEN_BOOK);
    const int mw = renderer.getTextWidth(UI_10_FONT_ID, msg, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, noteX + (noteW - mw) / 2,
                      noteY + (noteH - renderer.getLineHeight(UI_10_FONT_ID)) / 2, msg, true, EpdFontFamily::BOLD);
  }
}

void PhotoAlbumTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                                     const std::function<const char*(int index)>& buttonLabel,
                                     const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  const int labelLH = renderer.getLineHeight(UI_10_FONT_ID);
  const int iconSize = 32;
  const int sidePad = 14;
  const int usableW = std::max(80, rect.width - sidePad * 2);
  const int slotW = usableW / buttonCount;
  const int labelY = rect.y + 4;
  const int iconY = labelY + labelLH + 10;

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

    if (isSelected) {
      renderer.fillRoundedRect(iconX - 8, iconY - 6, iconSize + 16, iconSize + 12, 10, Color::LightGray);
      renderer.drawRoundedRect(iconX - 8, iconY - 6, iconSize + 16, iconSize + 12, 2, 10, true);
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
      renderer.fillRect(cx - 14, iconY + iconSize + 9, 28, 2, true);
    }
  }
}
