#include "PikachuTheme.h"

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
constexpr int kCoverRadius = 8;

// Crisp Pikachu Lightning Bolt selection cursor (14x18) — larger, sharper outline-only highlight!
constexpr uint16_t kBoltBlack[18] = {
    0x00FC, 0x01F8, 0x03F0, 0x07E0, 0x0FC0, 0x1F80, 0x3FFF, 0x3FFF, 0x1FFE,
    0x007E, 0x00FC, 0x01F8, 0x03E0, 0x07C0, 0x0F80, 0x0F00, 0x1C00, 0x1800,
};
void drawLightningCursor(const GfxRenderer& renderer, int x, int y, int scale = 1) {
  BaseTheme::drawBitSprite(renderer, x, y, scale, kBoltBlack, nullptr, nullptr, 14, 18, true);
}
}  // namespace

void PikachuTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                              const bool readerContext) const {
  // Keep header completely clean so nothing collides with Settings title, clock, battery, or Status Name.
  BaseTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
}

void PikachuTheme::drawTabBar(const GfxRenderer& renderer, Rect rect, const std::vector<TabInfo>& tabs,
                              const bool selected) const {
  if (tabs.empty()) return;

  const int padX = PikachuMetrics::values.contentSidePadding;
  const int barX = rect.x + padX;
  const int barW = std::max(60, rect.width - padX * 2);
  const int barH = std::max(28, rect.height - 8);
  const int barY = rect.y + (rect.height - barH) / 2;
  const int tabCount = static_cast<int>(tabs.size());

  renderer.drawRoundedRect(barX, barY, barW, barH, selected ? 2 : 1, 10, true);

  const int innerX = barX + 3;
  const int innerY = barY + 3;
  const int innerW = std::max(1, barW - 6);
  const int innerH = std::max(1, barH - 6);

  for (int i = 0; i < tabCount; ++i) {
    const int slotX = innerX + (i * innerW) / tabCount;
    const int nextSlotX = innerX + ((i + 1) * innerW) / tabCount;
    const int slotW = std::max(1, nextSlotX - slotX);
    TouchRegistry::getInstance().add(Rect{slotX, barY, slotW, barH}, i, TouchRegistry::Tab);

    const auto& tab = tabs[i];
    if (tab.selected) {
      renderer.fillRoundedRect(slotX, innerY, slotW, innerH, 8, Color::LightGray);
      renderer.drawRoundedRect(slotX, innerY, slotW, innerH, selected ? 2 : 1, 8, true);
    }
    const auto style = tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visible = renderer.truncatedText(UI_10_FONT_ID, tab.label, std::max(12, slotW - 8), style);
    const int textW = renderer.getTextWidth(UI_10_FONT_ID, visible.c_str(), style);
    const int textH = renderer.getLineHeight(UI_10_FONT_ID);
    renderer.drawText(UI_10_FONT_ID, slotX + (slotW - textW) / 2, innerY + (innerH - textH) / 2, visible.c_str(), true,
                      style);
  }
}

void PikachuTheme::drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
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
  const int rowH = (hasSub ? PikachuMetrics::values.listWithSubtitleRowHeight : PikachuMetrics::values.listRowHeight) * scale;
  const int gap = PikachuMetrics::values.listRowGap;
  const int rowStep = rowH + gap;
  const int pageItems = std::max(1, (rect.height + gap) / std::max(1, rowStep));
  const int safeSel = (selectedIndex >= 0 && selectedIndex < itemCount) ? selectedIndex : 0;
  const int pageStart = (safeSel / pageItems) * pageItems;
  const int sidePad = PikachuMetrics::values.contentSidePadding;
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

    // Crisp outline selection (zero heavy gray fill!) + larger 14x18 Pikachu Lightning Bolt mark!
    int leftX = rect.x + sidePad + 27;
    if (isSel) {
      renderer.drawRoundedRect(rect.x + sidePad, y, contentW, rowH, 2, 10, true);
      drawLightningCursor(renderer, rect.x + sidePad + 6, y + (rowH - 18) / 2, 1);
    }

    if (rowIcon != nullptr) {
      if (const auto* bmp = iconForName(rowIcon(i), 24)) {
        drawLucideIcon(renderer, *bmp, leftX, y + (rowH - static_cast<int>(bmp->h)) / 2);
        leftX += static_cast<int>(bmp->w) + 8;
      }
    }

    int rightLimit = rect.x + sidePad + contentW - 4;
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

void PikachuTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                       int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                       bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                       const BookReadingStats* stats, float progressPercent,
                                       const GlobalReadingStats* globalStats, const char* currentChapterTitle) const {
  (void)bufferRestored;
  (void)globalStats;
  (void)currentChapterTitle;

  const int bookCount = std::min(static_cast<int>(recentBooks.size()), PikachuMetrics::values.homeRecentBooksCount);
  const bool inCardDeck = (bookCount > 0 && selectorIndex >= 0 && selectorIndex < bookCount);
  int activeCardIdx = inCardDeck ? selectorIndex : (lastCardIndex >= 0 && lastCardIndex < bookCount ? lastCardIndex : 0);
  if (bookCount > 0 && activeCardIdx != lastCardIndex) {
    lastCardIndex = activeCardIdx;
    coverRendered = false;
    coverBufferStored = false;
  }

  // Giant Authentic Pokémon TCG Card: exact 2.5" x 3.5" (5:7 vertical portrait ratio)
  // Leaves generous ~38px at the bottom of the tile for bigger Pokéball deck indicators.
  const int dotsReserveH = bookCount > 1 ? 38 : 10;
  const int availH = std::max(300, rect.height - dotsReserveH - 8);
  const int cardH = std::min(556, availH);
  const int cardW = std::min((cardH * 5) / 7, std::max(220, rect.width - 44));
  const int cardX = rect.x + (rect.width - cardW) / 2;
  const int cardY = rect.y + 4 + (availH - cardH) / 2;

  constexpr int kTcgBorder = 12;  // Classic wide Pokémon card matte border
  const int inX = cardX + kTcgBorder;
  const int inY = cardY + kTcgBorder;
  const int inW = std::max(180, cardW - kTcgBorder * 2);
  const int inH = std::max(260, cardH - kTcgBorder * 2);

  // Low-burden e-ink TCG card shell: crisp white canvas + clean double border (zero heavy black/dark-gray fills
  // that stress the e-ink panel or leave ghosting when flipping cards).
  auto drawTcgCardShell = [&]() {
    if (bookCount > 1) {
      const int peekW = std::min(20, std::max(10, (cardX - rect.x) - 18));
      const int peekY = cardY + 28;
      const int peekH = std::max(160, cardH - 56);
      // Clean outlined peeking deck cards (Lyra Carousel feel with minimal e-ink burden)
      renderer.fillRoundedRect(cardX - peekW, peekY, peekW + 10, peekH, 10, Color::White);
      renderer.drawRoundedRect(cardX - peekW, peekY, peekW + 10, peekH, 1, 10, true);
      renderer.fillRoundedRect(cardX + cardW - 10, peekY, peekW + 10, peekH, 10, Color::White);
      renderer.drawRoundedRect(cardX + cardW - 10, peekY, peekW + 10, peekH, 1, 10, true);
    }
    renderer.fillRoundedRect(cardX, cardY, cardW, cardH, kCardRadius, Color::White);
    renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, kCardRadius, true);
    // Clean signature wide Pokémon TCG border band (crisp thin inner line, zero heavy dither flood)
    renderer.drawRoundedRect(inX, inY, inW, inH, 1, 7, true);
  };

  if (bookCount == 0) {
    drawTcgCardShell();
    renderer.drawText(UI_10_FONT_ID, inX + 10, inY + 10, "BASIC", true, EpdFontFamily::BOLD);
    BaseTheme::drawPokeball(renderer, inX + inW - 18, inY + 18, 8, true);
    const int artX = inX + 12;
    const int artY = inY + 40;
    const int artW = inW - 24;
    const int artH = std::max(160, (inH * 42) / 100);
    renderer.drawRect(artX, artY, artW, artH, true);
    BaseTheme::drawPokeball(renderer, artX + artW / 2, artY + artH / 2, 24, true);
    const std::string title =
        renderer.truncatedText(UI_12_FONT_ID, tr(STR_NO_OPEN_BOOK), inW - 24, EpdFontFamily::BOLD);
    const std::string hint = renderer.truncatedText(UI_10_FONT_ID, tr(STR_START_READING), inW - 24);
    const int tw = renderer.getTextWidth(UI_12_FONT_ID, title.c_str(), EpdFontFamily::BOLD);
    const int hw = renderer.getTextWidth(UI_10_FONT_ID, hint.c_str());
    renderer.drawText(UI_12_FONT_ID, inX + (inW - tw) / 2, artY + artH + 26, title.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, inX + (inW - hw) / 2, artY + artH + 26 + renderer.getLineHeight(UI_12_FONT_ID) + 8,
                      hint.c_str(), true);
    BaseTheme::drawPikachuProgressTrack(renderer, inX + 14, inY + inH - 22, inW - 28, 45.0f, 1);
    return;
  }

  TouchRegistry::getInstance().add(Rect{cardX, cardY, cardW, cardH}, activeCardIdx, TouchRegistry::Cover);

  // Authentic TCG vertical geometry inside big inner card face (inW ~ 376, inH ~ 536 on X3):
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int headerH = 38;
  const int artX = inX + 12;
  const int artY = inY + headerH + 4;
  const int artW = inW - 24;
  const int artH = std::min(232, std::max(156, (inH * 43) / 100));
  const int coverMaxH = std::min(PikachuMetrics::values.homeCoverHeight, artH - 12);
  const int coverMaxW = artW - 16;
  const RecentBook& book = recentBooks[activeCardIdx];

  if (!coverRendered) {
    // Draw clean TCG shell + crisp double-framed Artwork Window + real book cover once and snapshot.
    drawTcgCardShell();
    renderer.fillRect(artX, artY, artW, artH, false);
    renderer.drawRect(artX, artY, artW, artH, true);
    renderer.drawRect(artX + 3, artY + 3, artW - 6, artH - 6, true);

    bool hasCover = false;
    int drawnW = std::min((coverMaxH * 2) / 3, coverMaxW);
    int drawnH = coverMaxH;
    const std::string coverBmpPath =
        BaseTheme::resolveBookCoverBmpPath(book, 0, PikachuMetrics::values.homeCoverHeight);
    if (!coverBmpPath.empty()) {
      HalFile file;
      if (Storage.openFileForRead("HOME", coverBmpPath, file)) {
        Bitmap bitmap(file);
        if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
          hasCover = BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, artX + 8, artY + 6, artW - 16, artH - 12,
                                                        true, 0, false, &drawnW, &drawnH);
        }
        file.close();
      }
    }

    if (!hasCover) {
      const int cx = artX + (artW - drawnW) / 2;
      const int cy = artY + (artH - drawnH) / 2;
      BaseTheme::drawBookCoverJacketFallback(renderer, book, cx, cy, drawnW, drawnH, progressPercent, 6);
    }

    lastCoverWidth = drawnW;
    coverBufferStored = storeCoverBuffer();
    coverRendered = coverBufferStored;
  }

  const float trackPct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 0.0f;

  // --- 1. Authentic TCG Top Header Strip: [BASIC] Name .......... HP XX (Type Pokéball) ---
  renderer.fillRect(inX + 4, inY + 4, inW - 8, headerH - 2, false);
  const int hdrMidY = inY + 4 + (headerH - 4) / 2;

  const int ballCx = inX + inW - 18;
  BaseTheme::drawPokeball(renderer, ballCx, hdrMidY, 8, inCardDeck);
  char hpNumBuf[12];
  snprintf(hpNumBuf, sizeof(hpNumBuf), "%.0f", trackPct);
  const int hpNumW = renderer.getTextWidth(UI_12_FONT_ID, hpNumBuf, EpdFontFamily::BOLD);
  const int hpLblW = renderer.getTextWidth(SMALL_FONT_ID, "HP", EpdFontFamily::BOLD);
  const int hpNumX = ballCx - 13 - hpNumW;
  const int hpLblX = hpNumX - hpLblW - 3;
  renderer.drawText(UI_12_FONT_ID, hpNumX, hdrMidY - ui12LH / 2, hpNumBuf, true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, hpLblX, hdrMidY - smallLH / 2 + 2, "HP", true, EpdFontFamily::BOLD);

  // Low-burden outline stage pill (bold 2px border when focused, 1px when browsing bottom bar)
  const char* stageTag = "BASIC";
  const int tagW = renderer.getTextWidth(SMALL_FONT_ID, stageTag, EpdFontFamily::BOLD) + 10;
  const int tagH = smallLH + 4;
  const int tagX = inX + 10;
  renderer.drawRoundedRect(tagX, hdrMidY - tagH / 2, tagW, tagH, inCardDeck ? 2 : 1, tagH / 2, true);
  renderer.drawText(SMALL_FONT_ID, tagX + 5, hdrMidY - smallLH / 2, stageTag, true, EpdFontFamily::BOLD);

  const int nameX = tagX + tagW + 8;
  const int nameMaxW = std::max(40, hpLblX - nameX - 8);
  const int nameFont = BaseTheme::bookTitleFontFor(UI_12_FONT_ID, book.title.c_str());
  const int namePad = BaseTheme::cjkTopPad(renderer, nameFont, book.title.c_str());
  const std::string nameVis = renderer.truncatedText(nameFont, book.title.c_str(), nameMaxW, EpdFontFamily::BOLD);
  renderer.drawText(nameFont, nameX, hdrMidY - renderer.getLineHeight(nameFont) / 2 + namePad / 2, nameVis.c_str(),
                    true, EpdFontFamily::BOLD);

  // --- 2. Authentic Centered Pokédex Spec Strip directly beneath the Art Window (unique random-per-book NO.0XXX!) ---
  const int lowerTopY = artY + artH + 7;
  renderer.fillRect(inX + 4, lowerTopY, inW - 8, (inY + inH - 4) - lowerTopY, false);

  const uint16_t dexNo = BaseTheme::bookDexNumber(book);
  const int specX = artX + 6;
  const int specW = artW - 12;
  const int specPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, book.author.c_str());
  const int specH = smallLH + 6 + specPad;
  renderer.drawRect(specX, lowerTopY, specW, specH, true);
  char specBuf[96];
  const unsigned sessions =
      (stats != nullptr && stats->sessionCount > 0) ? static_cast<unsigned>(stats->sessionCount) : 1u;
  if (!book.author.empty()) {
    snprintf(specBuf, sizeof(specBuf), "NO.%04u  %s  LV.%u", static_cast<unsigned>(dexNo), book.author.c_str(),
             sessions);
  } else {
    snprintf(specBuf, sizeof(specBuf), "NO.%04u  Reader Book  LV.%u", static_cast<unsigned>(dexNo), sessions);
  }
  const std::string specVis = renderer.truncatedText(SMALL_FONT_ID, specBuf, specW - 14, EpdFontFamily::BOLD);
  const int specTextW = renderer.getTextWidth(SMALL_FONT_ID, specVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, specX + (specW - specTextW) / 2, lowerTopY + 3 + specPad, specVis.c_str(), true,
                    EpdFontFamily::BOLD);

  // --- 3. Authentic TCG Moveset / Stats + Running Pikachu Progress Track (minimalist energy dots, no Pokéball spam) ---
  const int footerH = smallLH + 10;
  const int footerTopY = inY + inH - footerH - 4;
  int moveY = lowerTopY + specH + 14;
  const int padX = 14;

  // Move 1: Read Time / Status .... duration
  char move1Val[24];
  const char* move1Label = "Read Time";
  if (stats != nullptr && stats->totalReadingSeconds > 0) {
    BookReadingStats::formatDuration(stats->totalReadingSeconds, move1Val, sizeof(move1Val));
  } else {
    move1Label = "Quick Read";
    snprintf(move1Val, sizeof(move1Val), "%s", progressPercent > 0.0f ? "In Progress" : "Unread");
  }
  renderer.drawRoundedRect(inX + padX + 2, moveY + ui12LH / 2 - 4, 9, 9, 1, 4, true);
  renderer.fillRect(inX + padX + 5, moveY + ui12LH / 2 - 1, 3, 3, true);
  const int m1ValW = renderer.getTextWidth(UI_12_FONT_ID, move1Val, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, inX + inW - padX - m1ValW, moveY, move1Val, true, EpdFontFamily::BOLD);
  const std::string m1LblVis =
      renderer.truncatedText(UI_12_FONT_ID, move1Label, std::max(40, inW - padX * 2 - 24 - m1ValW - 10),
                             EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, inX + padX + 18, moveY, m1LblVis.c_str(), true, EpdFontFamily::BOLD);
  moveY += ui12LH + 10;
  renderer.drawLine(inX + padX, moveY, inX + inW - padX, moveY, true);
  moveY += 12;

  // Move 2: Volt Dash .... XX%
  char pctBuf[12];
  snprintf(pctBuf, sizeof(pctBuf), "%.0f%%", trackPct);
  const int pctW = renderer.getTextWidth(UI_12_FONT_ID, pctBuf, EpdFontFamily::BOLD);
  renderer.drawRoundedRect(inX + padX + 2, moveY + ui12LH / 2 - 4, 9, 9, 1, 4, true);
  renderer.drawRoundedRect(inX + padX + 14, moveY + ui12LH / 2 - 4, 9, 9, 1, 4, true);
  renderer.drawText(UI_12_FONT_ID, inX + inW - padX - pctW, moveY, pctBuf, true, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, inX + padX + 30, moveY, "Volt Dash", true, EpdFontFamily::BOLD);
  moveY += ui12LH + 4;

  const int trackY = footerTopY - 12;
  if (trackY - moveY >= 74) {
    const char* flavor =
        trackPct >= 99.0f ? "Book completed! Ready for your next adventure."
                          : (trackPct > 0.0f ? "Pikachu sprints ahead as you turn each page."
                                             : "Open this book to start your reading journey.");
    const std::string fVis = renderer.truncatedText(SMALL_FONT_ID, flavor, inW - padX * 2);
    renderer.drawText(SMALL_FONT_ID, inX + padX, moveY, fVis.c_str(), true);
  }

  // Larger 72x51 Perler-bead Running Pikachu sprinting cleanly above the TCG footer
  if (trackY > moveY + 34) {
    BaseTheme::drawPikachuProgressTrack(renderer, inX + padX, trackY, inW - padX * 2,
                                        progressPercent >= 0.0f ? trackPct : 18.0f, 1);
  }

  // --- 4. Authentic TCG Bottom Footer Bar (clean text only, zero extra Pokéball clutter) ---
  renderer.drawLine(inX + 8, footerTopY, inX + inW - 8, footerTopY, true);
  const int footTextY = footerTopY + 5;
  renderer.drawText(SMALL_FONT_ID, inX + padX, footTextY, "TYPE: BOOK", true);
  char cardNoBuf[24];
  if (bookCount > 1) {
    snprintf(cardNoBuf, sizeof(cardNoBuf), "%d/%d  #%04u", activeCardIdx + 1, bookCount,
             static_cast<unsigned>(dexNo));
  } else {
    snprintf(cardNoBuf, sizeof(cardNoBuf), "#%04u", static_cast<unsigned>(dexNo));
  }
  const int cardNoW = renderer.getTextWidth(SMALL_FONT_ID, cardNoBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, inX + inW - padX - cardNoW, footTextY, cardNoBuf, true, EpdFontFamily::BOLD);

  // --- 5. Bigger Deck Dots / Pokéball below the Card with generous spacing (zero touching!) ---
  if (bookCount > 1) {
    const int dotsY = cardY + cardH + 21;
    renderer.fillRect(rect.x, cardY + cardH + 6, rect.width, 32, false);
    const int step = 26;
    const int totalW = (bookCount - 1) * step;
    const int startX = rect.x + (rect.width - totalW) / 2;
    for (int i = 0; i < bookCount; ++i) {
      const int dx = startX + i * step;
      if (i == activeCardIdx) {
        BaseTheme::drawPokeball(renderer, dx, dotsY, 8, true);
      } else {
        renderer.drawRoundedRect(dx - 5, dotsY - 5, 10, 10, 1, 5, true);
      }
    }
  }
}

void PikachuTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                                  const std::function<const char*(int index)>& buttonLabel,
                                  const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  // Lyra-style horizontal icon bar with low-burden e-ink contrast + larger 14x18 Lightning Bolt highlight!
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

    // Crisp outline + larger 14x18 top-right Pikachu Lightning Bolt cursor (clean clearance from label & icon!)
    if (isSelected) {
      renderer.drawRoundedRect(iconX - 11, iconY - 6, iconSize + 22, iconSize + 12, 2, 10, true);
      const int bx = iconX + iconSize + 2;
      const int by = iconY - 13;
      renderer.fillRect(bx - 1, by - 1, 16, 20, false);
      drawLightningCursor(renderer, bx, by, 1);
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
