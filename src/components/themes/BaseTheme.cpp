#include "BaseTheme.h"

#include <Epub.h>
#include <FreeInkUIGfxRenderer.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Txt.h>
#include <Xtc.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "CrossPointSettings.h"
#include "DeviceCapabilities.h"
#include "I18n.h"
#include "RecentBooksStore.h"
#include "activities/reader/BookReadingStats.h"
#include "components/TouchActionButtons.h"
#include "components/TouchRegistry.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/UiAppHelpers.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"

// Internal constants
namespace {
constexpr int homeMenuMargin = 20;
constexpr int homeMarginTop = 30;
constexpr int roundedRaffHeaderClockYOffset = 5;
constexpr int detachedHeaderBatteryTopInset = 5;

}  // namespace

void BaseTheme::drawBatteryOutline(const GfxRenderer& renderer, int x, int y, int battWidth, int rectHeight,
                                   const bool foregroundBlack) {
  // Top line
  renderer.drawLine(x + 1, y, x + battWidth - 3, y, foregroundBlack);
  // Bottom line
  renderer.drawLine(x + 1, y + rectHeight - 1, x + battWidth - 3, y + rectHeight - 1, foregroundBlack);
  // Left line
  renderer.drawLine(x, y + 1, x, y + rectHeight - 2, foregroundBlack);
  // Battery end
  renderer.drawLine(x + battWidth - 2, y + 1, x + battWidth - 2, y + rectHeight - 2, foregroundBlack);
  renderer.drawPixel(x + battWidth - 1, y + 3, foregroundBlack);
  renderer.drawPixel(x + battWidth - 1, y + rectHeight - 4, foregroundBlack);
  renderer.drawLine(x + battWidth - 0, y + 4, x + battWidth - 0, y + rectHeight - 5, foregroundBlack);
}

void BaseTheme::drawBatteryLightningBolt(const GfxRenderer& renderer, int boltX, int boltY,
                                         const bool foregroundBlack) {
  // Draw lightning bolt (white/inverted on black fill for visibility)
  renderer.drawLine(boltX + 4, boltY + 0, boltX + 5, boltY + 0, foregroundBlack);
  renderer.drawLine(boltX + 3, boltY + 1, boltX + 4, boltY + 1, foregroundBlack);
  renderer.drawLine(boltX + 2, boltY + 2, boltX + 5, boltY + 2, foregroundBlack);
  renderer.drawLine(boltX + 3, boltY + 3, boltX + 4, boltY + 3, foregroundBlack);
  renderer.drawLine(boltX + 2, boltY + 4, boltX + 3, boltY + 4, foregroundBlack);
  renderer.drawLine(boltX + 1, boltY + 5, boltX + 4, boltY + 5, foregroundBlack);
  renderer.drawLine(boltX + 2, boltY + 6, boltX + 3, boltY + 6, foregroundBlack);
  renderer.drawLine(boltX + 1, boltY + 7, boltX + 2, boltY + 7, foregroundBlack);
}

void BaseTheme::fillBatteryIcon(const GfxRenderer& renderer, Rect rect, uint16_t percentage,
                                const bool foregroundBlack) const {
  const bool charging = gpio.isUsbConnected();

  if (charging) {
    // Solid fill when charging so lightning bolt is visible.
    renderer.fillRect(rect.x + 2, rect.y + 2, rect.width - 5, rect.height - 4, foregroundBlack);
    drawBatteryLightningBolt(renderer, rect.x + 4, rect.y + 2, !foregroundBlack);
  } else {
    if (percentage > 10) {
      renderer.fillRect(rect.x + 2, rect.y + 2, 3, rect.height - 4, foregroundBlack);
    }
    if (percentage > 40) {
      renderer.fillRect(rect.x + 6, rect.y + 2, 3, rect.height - 4, foregroundBlack);
    }
    if (percentage > 70) {
      renderer.fillRect(rect.x + 10, rect.y + 2, 3, rect.height - 4, foregroundBlack);
    }
  }
}

void BaseTheme::drawBatteryLeft(const GfxRenderer& renderer, Rect rect, const bool showPercentage,
                                const bool foregroundBlack) const {
  // Left aligned: icon on left, percentage on right (reader mode)
  const uint16_t percentage = powerManager.getBatteryPercentage();
  // The icon's nub makes its visual center sit slightly below its bounding
  // box. Lift it one pixel to center it with the percentage text.
  const int y = rect.y + 5;

  if (showPercentage) {
    const auto percentageText = std::to_string(percentage) + "%";
    renderer.drawText(SMALL_FONT_ID, rect.x + batteryPercentSpacing + rect.width, rect.y, percentageText.c_str(),
                      foregroundBlack);
  }

  const Rect iconRect{rect.x, y, rect.width, rect.height};
  drawBatteryOutline(renderer, rect.x, y, rect.width, rect.height, foregroundBlack);
  fillBatteryIcon(renderer, iconRect, percentage, foregroundBlack);
}

void BaseTheme::drawBatteryRight(const GfxRenderer& renderer, Rect rect, const bool showPercentage,
                                 const bool foregroundBlack) const {
  // Right aligned: percentage on left, icon on right (UI headers)
  // rect.x is already positioned for the icon (drawHeader calculated it)
  const uint16_t percentage = powerManager.getBatteryPercentage();
  const int y = rect.y + 5;

  if (showPercentage) {
    const auto percentageText = std::to_string(percentage) + "%";
    const int textWidth = renderer.getTextWidth(SMALL_FONT_ID, percentageText.c_str());
    renderer.drawText(SMALL_FONT_ID, rect.x - textWidth - batteryPercentSpacing, rect.y, percentageText.c_str(),
                      foregroundBlack);
  }

  const Rect iconRect{rect.x, y, rect.width, rect.height};
  drawBatteryOutline(renderer, rect.x, y, rect.width, rect.height, foregroundBlack);
  fillBatteryIcon(renderer, iconRect, percentage, foregroundBlack);
}

int BaseTheme::homeHeaderClockTextYOffset(const GfxRenderer& renderer) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int statusBarHeight = std::max(UITheme::getStatusBarHeight(), metrics.statusBarVerticalMargin);
  const int centeredClockY = (statusBarHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
  return homeHeaderTopInset - centeredClockY;
}

Rect BaseTheme::buttonMenuTouchTarget(const Rect rowRect, const Rect menuRect, const bool isLastItem,
                                      const int rowSpacing) {
  if (!isLastItem) return rowRect;

  const int touchTop = std::max(menuRect.y, rowRect.y - rowSpacing / 2);
  const int rowBottom = rowRect.y + rowRect.height;
  const int menuBottom = menuRect.y + menuRect.height;
  return Rect{rowRect.x, touchTop, rowRect.width, std::max(rowBottom, menuBottom) - touchTop};
}

void BaseTheme::drawProgressBar(const GfxRenderer& renderer, Rect rect, const size_t current,
                                const size_t total) const {
  if (total == 0) {
    return;
  }

  // Use 64-bit arithmetic to avoid overflow for large files
  const int percent = static_cast<int>((static_cast<uint64_t>(current) * 100) / total);

  // Draw outline
  renderer.drawRect(rect.x, rect.y, rect.width, rect.height);

  // Draw filled portion
  const int fillWidth = (rect.width - 4) * percent / 100;
  if (fillWidth > 0) {
    renderer.fillRect(rect.x + 2, rect.y + 2, fillWidth, rect.height - 4);
  }

  // Draw percentage text centered below bar
  const std::string percentText = std::to_string(percent) + "%";
  renderer.drawCenteredText(UI_10_FONT_ID, rect.y + rect.height + 15, percentText.c_str());
}

void BaseTheme::drawButtonHints(GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                                const char* btn4, const bool allowInvertedText) const {
  if (gpio.hasTouch()) return;

  const GfxRenderer::Orientation orig_orientation = renderer.getOrientation();
  const bool invertText = allowInvertedText && orig_orientation == GfxRenderer::Orientation::PortraitInverted;
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);

  const int pageHeight = renderer.getScreenHeight();
  constexpr int buttonWidth = 106;
  constexpr int buttonHeight = BaseMetrics::values.buttonHintsHeight;
  constexpr int buttonY = BaseMetrics::values.buttonHintsHeight;  // Distance from bottom
  constexpr int textYOffset = 7;                                  // Distance from top of button to text baseline
  // Keyed to the portrait panel width: the 528-wide X3 gets more spacing than
  // the 480-wide boards (X4, X4 Pro, and the other 800x480 panels).
  constexpr int narrowButtonPositions[] = {25, 130, 245, 350};
  constexpr int wideButtonPositions[] = {38, 154, 268, 384};
  const int* buttonPositions = renderer.getScreenWidth() >= 528 ? wideButtonPositions : narrowButtonPositions;
  const char* labels[] = {btn1, btn2, btn3, btn4};

  for (int i = 0; i < 4; i++) {
    const int x = buttonPositions[i];
    if (labels[i] != nullptr && labels[i][0] != '\0') {
      TouchRegistry::getInstance().add(Rect{x, pageHeight - buttonY, buttonWidth, buttonHeight}, i,
                                       TouchRegistry::Button);
      renderer.fillRect(x, pageHeight - buttonY, buttonWidth, buttonHeight, false);
      renderer.drawRect(x, pageHeight - buttonY, buttonWidth, buttonHeight);
    } else if (labels[i] != nullptr) {
      // Fast refreshes retain the previous hint pixels. Clear a label that was
      // present on the last screen before leaving this button slot inactive.
      renderer.fillRect(x, pageHeight - buttonY, buttonWidth, buttonHeight, false);
    }
  }

  renderer.setOrientation(invertText ? GfxRenderer::Orientation::PortraitInverted : GfxRenderer::Orientation::Portrait);
  const int textY = invertText ? textYOffset : pageHeight - buttonY + textYOffset;

  for (int i = 0; i < 4; i++) {
    if (labels[i] != nullptr && labels[i][0] != '\0') {
      const int x = buttonPositions[invertText ? 3 - i : i];
      // Long translations would run into the next button: cut them to fit.
      const std::string label = renderer.truncatedText(UI_10_FONT_ID, labels[i], buttonWidth - 4);
      const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, label.c_str());
      const int textX = x + (buttonWidth - 1 - textWidth) / 2;
      renderer.drawText(UI_10_FONT_ID, textX, textY, label.c_str());
    }
  }

  renderer.setOrientation(orig_orientation);
}

void BaseTheme::drawSideButtonHints(const GfxRenderer& renderer, const char* topBtn, const char* bottomBtn) const {
  if (gpio.hasTouch()) return;

  const int screenWidth = renderer.getScreenWidth();
  constexpr int buttonWidth = BaseMetrics::values.sideButtonHintsWidth;  // Width on screen (height when rotated)
  constexpr int buttonHeight = 96;                                       // Larger height on screen for crisp visibility
  constexpr int buttonMargin = 4;

  auto drawHintLabel = [&](int boxX, int boxY, const char* text) {
    const std::string vis = renderer.truncatedText(UI_10_FONT_ID, text, buttonHeight - 10, EpdFontFamily::BOLD);
    const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, vis.c_str(), EpdFontFamily::BOLD);
    const int textHeight = renderer.getTextHeight(UI_10_FONT_ID);
    const int textX = boxX + (buttonWidth - textHeight) / 2;
    const int textY = boxY + (buttonHeight + textWidth) / 2;
    renderer.drawTextRotated90CW(UI_10_FONT_ID, textX, textY, vis.c_str(), true, EpdFontFamily::BOLD);
  };

  if (deviceHasEdgeSideButtons(gpio)) {
    // Edge-button layout (X3, X4 Pro): Up on left side, Down on right side, positioned higher
    constexpr int x3ButtonY = 148;

    if (topBtn != nullptr && topBtn[0] != '\0') {
      const int leftX = buttonMargin;
      renderer.drawRect(leftX, x3ButtonY, buttonWidth, buttonHeight);
      renderer.drawRect(leftX + 1, x3ButtonY + 1, buttonWidth - 2, buttonHeight - 2);
      drawHintLabel(leftX, x3ButtonY, topBtn);
    }

    if (bottomBtn != nullptr && bottomBtn[0] != '\0') {
      const int rightX = screenWidth - buttonMargin - buttonWidth;
      renderer.drawRect(rightX, x3ButtonY, buttonWidth, buttonHeight);
      renderer.drawRect(rightX + 1, x3ButtonY + 1, buttonWidth - 2, buttonHeight - 2);
      drawHintLabel(rightX, x3ButtonY, bottomBtn);
    }
  } else {
    // X4 layout: Both buttons stacked on right side
    constexpr int topButtonY = 335;
    const char* labels[] = {topBtn, bottomBtn};
    const int x = screenWidth - buttonMargin - buttonWidth;

    if (topBtn != nullptr && topBtn[0] != '\0') {
      renderer.drawLine(x, topButtonY, x + buttonWidth - 1, topButtonY);
      renderer.drawLine(x, topButtonY, x, topButtonY + buttonHeight - 1);
      renderer.drawLine(x + buttonWidth - 1, topButtonY, x + buttonWidth - 1, topButtonY + buttonHeight - 1);
    }

    if ((topBtn != nullptr && topBtn[0] != '\0') || (bottomBtn != nullptr && bottomBtn[0] != '\0')) {
      renderer.drawLine(x, topButtonY + buttonHeight, x + buttonWidth - 1, topButtonY + buttonHeight);
    }

    if (bottomBtn != nullptr && bottomBtn[0] != '\0') {
      renderer.drawLine(x, topButtonY + buttonHeight, x, topButtonY + 2 * buttonHeight - 1);
      renderer.drawLine(x + buttonWidth - 1, topButtonY + buttonHeight, x + buttonWidth - 1,
                        topButtonY + 2 * buttonHeight - 1);
      renderer.drawLine(x, topButtonY + 2 * buttonHeight - 1, x + buttonWidth - 1, topButtonY + 2 * buttonHeight - 1);
    }

    for (int i = 0; i < 2; i++) {
      if (labels[i] != nullptr && labels[i][0] != '\0') {
        const int y = topButtonY + i * buttonHeight;
        drawHintLabel(x, y, labels[i]);
      }
    }
  }
}

int BaseTheme::getListRowStep(bool hasSubtitle, const int rowHeightScale) const {
  const int rowScale = std::max(1, rowHeightScale);
  int rowHeight =
      ((hasSubtitle) ? BaseMetrics::values.listWithSubtitleRowHeight : BaseMetrics::values.listRowHeight) * rowScale;
  return rowHeight;
}

int BaseTheme::getListPageItems(int contentHeight, bool hasSubtitle, const int rowHeightScale) const {
  const int rowStep = getListRowStep(hasSubtitle, rowHeightScale);
  if (rowStep <= 0) return 1;
  return std::max(1, contentHeight / rowStep);
}

void BaseTheme::drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                         const std::function<std::string(int index)>& rowTitle,
                         const std::function<std::string(int index)>& rowSubtitle,
                         const std::function<UIIcon(int index)>& rowIcon,
                         const std::function<std::string(int index)>& rowValue, bool highlightValue,
                         const std::function<bool(int index)>& rowDimmed,
                         const std::function<bool(int index)>& isHeader, const int rowHeightScale,
                         const bool showSelection) const {
  const int rowScale = std::max(1, rowHeightScale);
  int rowHeight =
      ((rowSubtitle != nullptr) ? BaseMetrics::values.listWithSubtitleRowHeight : BaseMetrics::values.listRowHeight) *
      rowScale;
  int pageItems = rowHeight > 0 ? std::max(1, rect.height / rowHeight) : 1;
  constexpr int sectionHeaderTopPadding = 15;

  const int totalPages = (itemCount + pageItems - 1) / pageItems;
  if (totalPages > 1) {
    constexpr int indicatorWidth = 20;
    constexpr int arrowSize = 6;
    constexpr int margin = 15;  // Offset from right edge

    const int centerX = rect.x + rect.width - indicatorWidth / 2 - margin;
    const int indicatorTop = rect.y;  // Offset to avoid overlapping side button hints
    const int indicatorBottom = rect.y + rect.height - arrowSize;

    // Draw up arrow at top (^) - narrow point at top, wide base at bottom
    for (int i = 0; i < arrowSize; ++i) {
      const int lineWidth = 1 + i * 2;
      const int startX = centerX - i;
      renderer.drawLine(startX, indicatorTop + i, startX + lineWidth - 1, indicatorTop + i);
    }

    // Draw down arrow at bottom (v) - wide base at top, narrow point at bottom
    for (int i = 0; i < arrowSize; ++i) {
      const int lineWidth = 1 + (arrowSize - 1 - i) * 2;
      const int startX = centerX - (arrowSize - 1 - i);
      renderer.drawLine(startX, indicatorBottom - arrowSize + 1 + i, startX + lineWidth - 1,
                        indicatorBottom - arrowSize + 1 + i);
    }
  }

  // Draw selection (skip header rows) — screen-friendly LightGray dither + crisp hairline
  int contentWidth = rect.width - 5;
  constexpr int maxValueWidth = 240;
  constexpr int minValueGap = 10;

  // Draw all items
  const auto pageStartIndex = selectedIndex / pageItems * pageItems;
  const int rectBottom = rect.y + rect.height;
  if (showSelection && selectedIndex >= 0 && !(isHeader && isHeader(selectedIndex))) {
    int selY = rect.y;
    for (int j = pageStartIndex; j < selectedIndex; j++) {
      selY += rowHeight;
      if (isHeader && isHeader(j + 1)) selY += sectionHeaderTopPadding;
    }
    if (selY + rowHeight <= rectBottom) {
      renderer.fillRectDither(rect.x, selY - 2, rect.width, rowHeight, Color::LightGray);
      renderer.drawRect(rect.x, selY - 2, rect.width, rowHeight, true);
    }
  }

  // Draw all visible page items
  for (int i = pageStartIndex; i < itemCount && i < pageStartIndex + pageItems; i++) {
    const int itemY = rect.y + (i % pageItems) * rowHeight;
    if (!(isHeader && isHeader(i))) {
      TouchRegistry::getInstance().add(Rect{rect.x, itemY - 2, rect.width, rowHeight}, i, TouchRegistry::Item);
    }

    int rowTextWidth = contentWidth - BaseMetrics::values.contentSidePadding * 2;
    std::string valueText;
    if (rowValue != nullptr) {
      valueText = rowValue(i);
      if (!valueText.empty()) {
        int maxValW = std::max(0, rowTextWidth - 40 - minValueGap);
        valueText = renderer.truncatedText(UI_10_FONT_ID, valueText.c_str(), maxValW);
        int valueWidth = renderer.getTextWidth(UI_10_FONT_ID, valueText.c_str()) + minValueGap;
        rowTextWidth -= valueWidth;
      }
    }

    auto itemName = rowTitle(i);
    auto font = UI_10_FONT_ID;
    const bool isSel = showSelection && i == selectedIndex;
    const auto rowStyle = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    auto item = renderer.truncatedText(font, itemName.c_str(), rowTextWidth, rowStyle);
    if (isHeader && isHeader(i)) {
      renderer.drawText(font, rect.x + BaseMetrics::values.contentSidePadding, itemY, item.c_str(), true,
                        EpdFontFamily::BOLD);
      continue;
    }
    renderer.drawText(font, rect.x + BaseMetrics::values.contentSidePadding, itemY, item.c_str(), true, rowStyle);

    // Apply checkerboard dither to create gray text effect for dimmed items
    if (rowDimmed && rowDimmed(i) && !isSel) {
      const int titleWidth = renderer.getTextWidth(font, item.c_str());
      const int lineH = renderer.getLineHeight(font);
      const int tx = rect.x + BaseMetrics::values.contentSidePadding;
      for (int py = itemY; py < itemY + lineH; py++)
        for (int px = tx; px < tx + titleWidth; px++)
          if ((px + py) % 2 == 0) renderer.drawPixel(px, py, false);
    }

    if (rowSubtitle != nullptr) {
      std::string subtitleText = rowSubtitle(i);
      if (!subtitleText.empty()) {
        auto subtitle = renderer.truncatedText(SMALL_FONT_ID, subtitleText.c_str(), rowTextWidth);
        renderer.drawText(SMALL_FONT_ID, rect.x + BaseMetrics::values.contentSidePadding, itemY + 22, subtitle.c_str(),
                          true);
      }
    }

    if (!valueText.empty()) {
      const auto valueTextWidth = renderer.getTextWidth(UI_10_FONT_ID, valueText.c_str(), rowStyle);
      int valueY = itemY;
      if (rowSubtitle != nullptr) {
        valueY = itemY + 10;
      }
      renderer.drawText(UI_10_FONT_ID, rect.x + contentWidth - BaseMetrics::values.contentSidePadding - valueTextWidth,
                        valueY, valueText.c_str(), true, rowStyle);
    }
  }
}

void BaseTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                           const bool readerContext) const {
  namespace fui = freeink::ui;
  const auto spec = uiScaleSpec();
  fui::GfxRendererFrame<1> ui(renderer, spec.smallFontId, spec.bodyFontId, spec.titleFontId);
  const fui::ThemeTokens tokens = uiThemeTokens(ui.target);
  ui.target.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  const fui::Rect band{static_cast<int16_t>(rect.x), static_cast<int16_t>(rect.y), static_cast<int16_t>(rect.width),
                       static_cast<int16_t>(rect.height)};

  const bool showHeaderClock = halClock.isAvailable() && (readerContext ? SETTINGS.shouldShowClockInReader()
                                                                        : SETTINGS.shouldShowClockOutsideReader());
  const bool showBatteryPercentage =
      SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  const uint16_t percentage = powerManager.getBatteryPercentage();
  char percentText[8];
  snprintf(percentText, sizeof(percentText), "%u%%", static_cast<unsigned>(percentage));
  constexpr int16_t batteryNubWidth = 2;
  int16_t batteryReserve = static_cast<int16_t>(metrics.batteryWidth + batteryNubWidth);
  if (showBatteryPercentage) {
    batteryReserve = static_cast<int16_t>(
        batteryReserve + batteryPercentSpacing +
        ui.target.measureText(fui::GfxRendererTarget::FONT_SMALL, percentText, tokens.smallText).width);
  }

  fui::HeaderProps props;
  props.title = title;
  props.rightLabel = subtitle;
  props.borderEdges = fui::EdgeBottom;
  props.titleText = tokens.titleText;
  const bool hasVisibleTitle = title != nullptr && title[0] != '\0';
  props.titleText.align = showHeaderClock && hasVisibleTitle ? fui::TextAlign::Left : tokens.headerTitleAlign;
  props.subtitleText = tokens.smallText;
  props.styles = tokens.popup;
  props.sidePadding = tokens.headerSidePadding;
  const bool batteryLeft = metrics.headerBatterySide == 1;
  const bool batteryDetached = metrics.headerBatteryDetached;
  const bool roundedRaffCompactHeader = !readerContext &&
                                        SETTINGS.uiTheme == CrossPointSettings::UI_THEME::ROUNDEDRAFF &&
                                        rect.height != metrics.homeTopPadding;
  const bool lyraHeader = SETTINGS.uiTheme == CrossPointSettings::UI_THEME::LYRA ||
                          SETTINGS.uiTheme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const bool roundedRaffHeader = !readerContext && SETTINGS.uiTheme == CrossPointSettings::UI_THEME::ROUNDEDRAFF;
  const int clockYOffset = roundedRaffHeader
                               ? roundedRaffHeaderClockYOffset
                               : (!hasVisibleTitle && !readerContext ? homeHeaderClockTextYOffset(renderer) : 0);
  if (batteryDetached) {
    const int titleLineHeight = ui.target.lineHeight(fui::GfxRendererTarget::FONT_TITLE);
    const int titleTop = static_cast<int>(band.height) - tokens.headerUnderline - tokens.spaceMd - titleLineHeight;
    props.titleOffsetY = static_cast<int16_t>(titleTop - (static_cast<int>(band.height) - titleLineHeight) / 2);
  } else {
    const int16_t reserve = static_cast<int16_t>(batteryReserve + tokens.spaceMd);
    if (batteryLeft) {
      props.leftReserve = reserve;
    } else {
      props.rightReserve = reserve;
    }
  }
  if (title != nullptr && props.styles.normal.border.kind == fui::PaintKind::None && tokens.headerUnderline > 0) {
    props.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    props.styles.normal.borderWidth = tokens.headerUnderline;
  }
  fui::header(ui.frame, band, props);

  const int16_t batteryEdgeInset = batteryDetached ? 12 : tokens.headerSidePadding;
  const int16_t batteryX = batteryLeft ? static_cast<int16_t>(band.x + batteryEdgeInset)
                                       : static_cast<int16_t>(band.right() - batteryEdgeInset - batteryReserve);
  // Lyra places its battery in the top status lane. Align the percentage text
  // to the clock's text row, while the shared icon helper keeps the glyph
  // vertically aligned with that label.
  const int16_t batteryY = [&] {
    if (batteryDetached && lyraHeader) {
      const int statusBarHeight = std::max(UITheme::getStatusBarHeight(), metrics.statusBarVerticalMargin);
      return static_cast<int16_t>(rect.y + (statusBarHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2 +
                                  UITheme::getTopStatusBarInset(renderer) + clockYOffset);
    }

    // RoundedRaff's Home header is taller than ordinary headers. Shift compact
    // headers to its battery baseline; Home already has that extra height.
    return static_cast<int16_t>(
        band.y + UITheme::getTopStatusBarInset(renderer) +
        (batteryDetached
             ? detachedHeaderBatteryTopInset
             : (roundedRaffCompactHeader ? std::max(0, (metrics.homeTopPadding - metrics.headerHeight) / 2) : 0)));
  }();
  const int16_t batteryIconX =
      batteryLeft ? batteryX : static_cast<int16_t>(batteryX + batteryReserve - metrics.batteryWidth - batteryNubWidth);
  const Rect batteryRect{batteryIconX, batteryY, metrics.batteryWidth, metrics.batteryHeight};
  if (batteryLeft) {
    drawBatteryLeft(renderer, batteryRect, showBatteryPercentage);
  } else {
    drawBatteryRight(renderer, batteryRect, showBatteryPercentage);
  }

  drawTopStatusBarClock(renderer, rect.y, nullptr, readerContext, clockYOffset);

  if (!readerContext) {
    const int ownerRightX = batteryLeft ? (band.right() - batteryEdgeInset) : (batteryX - 10);
    drawTopStatusOwnerName(renderer, batteryY, ownerRightX, false);
    if (hasVisibleTitle) {
      const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
      const int botY = rect.y + rect.height - 1;
      if (activeTheme == CrossPointSettings::UI_THEME::MARIO) {
        // 8-bit NES double-rule & pixel corner rivets
        renderer.drawLine(rect.x + 12, botY - 4, rect.x + rect.width - 12, botY - 4, true);
        renderer.fillRect(rect.x + 12, botY - 8, 5, 5, true);
        renderer.fillRect(rect.x + rect.width - 17, botY - 8, 5, 5, true);
      } else if (activeTheme == CrossPointSettings::UI_THEME::ZEN) {
        // Comic-panel crisp double rule
        renderer.fillRect(rect.x, botY - 2, rect.width, 3, true);
      } else if (activeTheme == CrossPointSettings::UI_THEME::PHOTO_ALBUM) {
        // Scrapbook dashed gallery rule
        for (int dx = rect.x + 14; dx < rect.x + rect.width - 14; dx += 8) {
          renderer.drawLine(dx, botY - 4, dx + 4, botY - 4, true);
        }
      } else if (activeTheme == CrossPointSettings::UI_THEME::BOOK) {
        // Literary bookplate double rule
        renderer.drawLine(rect.x + 22, botY - 4, rect.x + rect.width - 22, botY - 4, true);
      } else if (activeTheme == CrossPointSettings::UI_THEME::PIKACHU) {
        // Collector card mini Pokéball emblem on right of header line
        drawPokeball(renderer, rect.x + rect.width - 26, botY - 12, 7, true);
      }
    }
  }
}

void BaseTheme::drawSubHeader(const GfxRenderer& renderer, Rect rect, const char* label, const char* rightLabel) const {
  constexpr int underlineHeight = 2;  // Height of selection underline
  constexpr int underlineGap = 4;     // Gap between text and underline
  constexpr int maxListValueWidth = 200;

  int currentX = rect.x + BaseMetrics::values.contentSidePadding;
  int rightSpace = BaseMetrics::values.contentSidePadding;
  if (rightLabel) {
    auto truncatedRightLabel =
        renderer.truncatedText(SMALL_FONT_ID, rightLabel, maxListValueWidth, EpdFontFamily::REGULAR);
    int rightLabelWidth = renderer.getTextWidth(SMALL_FONT_ID, truncatedRightLabel.c_str());
    renderer.drawText(SMALL_FONT_ID, rect.x + rect.width - BaseMetrics::values.contentSidePadding - rightLabelWidth,
                      rect.y + 7, truncatedRightLabel.c_str());
    rightSpace += rightLabelWidth + 10;
  }

  auto truncatedLabel = renderer.truncatedText(
      UI_12_FONT_ID, label, rect.width - BaseMetrics::values.contentSidePadding - rightSpace, EpdFontFamily::REGULAR);
  renderer.drawText(UI_12_FONT_ID, currentX, rect.y, truncatedLabel.c_str(), true, EpdFontFamily::REGULAR);
}

void BaseTheme::drawTabBar(const GfxRenderer& renderer, const Rect rect, const std::vector<TabInfo>& tabs,
                           bool selected) const {
  constexpr int underlineHeight = 2;  // Height of selection underline
  constexpr int underlineGap = 4;     // Gap between text and underline

  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);

  int currentX = rect.x + BaseMetrics::values.contentSidePadding;

  for (size_t i = 0; i < tabs.size(); ++i) {
    const auto& tab = tabs[i];
    const int textWidth =
        renderer.getTextWidth(UI_12_FONT_ID, tab.label, tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    TouchRegistry::getInstance().add(
        Rect{currentX - 3, rect.y, textWidth + BaseMetrics::values.tabSpacing, rect.height}, static_cast<int>(i),
        TouchRegistry::Tab);

    // Draw underline for selected tab
    if (tab.selected) {
      if (selected) {
        renderer.fillRect(currentX - 3, rect.y, textWidth + 6, lineHeight + underlineGap);
      } else {
        renderer.fillRect(currentX, rect.y + lineHeight + underlineGap, textWidth, underlineHeight);
      }
    }

    // Draw tab label
    renderer.drawText(UI_12_FONT_ID, currentX, rect.y, tab.label, !(tab.selected && selected),
                      tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

    currentX += textWidth + BaseMetrics::values.tabSpacing;
  }
}

bool BaseTheme::tabIndexFromPoint(const GfxRenderer& renderer, const Rect rect, const std::vector<TabInfo>& tabs,
                                  const int x, const int y, int& index) const {
  if (tabs.empty() || y < rect.y || y >= rect.y + rect.height) {
    return false;
  }

  int currentX = rect.x + BaseMetrics::values.contentSidePadding;
  for (size_t i = 0; i < tabs.size(); i++) {
    const auto& tab = tabs[i];
    const int textWidth =
        renderer.getTextWidth(UI_12_FONT_ID, tab.label, tab.selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    const int left = (i == 0) ? rect.x : currentX - BaseMetrics::values.tabSpacing / 2;
    const int right = currentX + textWidth + BaseMetrics::values.tabSpacing / 2;
    if (x >= left && x < right) {
      index = static_cast<int>(i);
      return true;
    }
    currentX += textWidth + BaseMetrics::values.tabSpacing;
  }

  return false;
}

// Draw the "Recent Book" cover card on the home screen
// TODO: Refactor method to make it cleaner, split into smaller methods
void BaseTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                    int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                    bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                    const BookReadingStats* /*stats*/, float progressPercent,
                                    const GlobalReadingStats* /*globalStats*/,
                                    const char* /*currentChapterTitle*/) const {
  const bool hasContinueReading = !recentBooks.empty();
  const bool bookSelected = hasContinueReading && selectorIndex == 0;

  // --- Top "book" card for the current title (selectorIndex == 0) ---
  // When there's no cover image, use fixed size (half screen)
  // When there's cover image, adapt width to image aspect ratio, keep height fixed at 400px
  const int baseHeight = rect.height;  // Fixed height (400px)

  int bookWidth, bookX;
  bool hasCoverImage = false;

  std::string resolvedCoverPath;
  if (hasContinueReading) {
    resolvedCoverPath = BaseTheme::resolveBookCoverBmpPath(recentBooks[0], 0, BaseMetrics::values.homeCoverHeight);

    FsFile file;
    if (!resolvedCoverPath.empty() && Storage.openFileForRead("HOME", resolvedCoverPath, file)) {
      Bitmap bitmap(file);
      if (bitmap.parseHeaders() == BmpReaderError::Ok) {
        hasCoverImage = true;
        const int imgWidth = bitmap.getWidth();
        const int imgHeight = bitmap.getHeight();

        // Calculate width based on aspect ratio, maintaining baseHeight
        if (imgWidth > 0 && imgHeight > 0) {
          const float aspectRatio = static_cast<float>(imgWidth) / static_cast<float>(imgHeight);
          bookWidth = static_cast<int>(baseHeight * aspectRatio);

          // Ensure width doesn't exceed reasonable limits (max 90% of screen width)
          const int maxWidth = static_cast<int>(rect.width * 0.9f);
          if (bookWidth > maxWidth) {
            bookWidth = maxWidth;
          }
        } else {
          bookWidth = rect.width / 2;  // Fallback
        }
      }
      file.close();
    }
  }

  if (!hasCoverImage) {
    // Classic 2:3 book proportion
    bookWidth = std::min(rect.width / 2, (baseHeight * 2) / 3);
  }

  bookX = rect.x + (rect.width - bookWidth) / 2;
  const int bookY = rect.y;
  const int bookHeight = baseHeight;
  if (hasContinueReading) {
    TouchRegistry::getInstance().add(Rect{bookX, bookY, bookWidth, bookHeight}, 0, TouchRegistry::Cover);
  }

  // Bookmark dimensions (compact so it NEVER overlaps Japanese/Myanmar/English titles inside Classic book card!)
  const int bookmarkWidth = std::min(16, std::max(12, bookWidth / 10));
  const int bookmarkHeight = std::min(30, std::max(22, bookHeight / 8));
  const int bookmarkX = bookX + bookWidth - bookmarkWidth - 10;
  const int bookmarkY = bookY + 2;

  // Draw book card regardless, fill with message based on `hasContinueReading`
  {
    if (hasContinueReading && hasCoverImage && !coverRendered) {
      FsFile file;
      if (Storage.openFileForRead("HOME", resolvedCoverPath, file)) {
        Bitmap bitmap(file);
        if (bitmap.parseHeaders() == BmpReaderError::Ok) {
          // Dead-center cover bitmap inside the Classic book frame (even when thumbnail BMP is smaller!)
          renderer.fillRect(bookX, bookY, bookWidth, bookHeight, false);
          drawCenteredCoverBitmap(renderer, bitmap, bookX, bookY, bookWidth, bookHeight, false, 0, false);
          renderer.drawRect(bookX, bookY, bookWidth, bookHeight);
          coverBufferStored = storeCoverBuffer();
          coverRendered = coverBufferStored;
        }
        file.close();
      }
    }

    if (!bufferRestored && !coverRendered) {
      // Crisp white book card (NEVER paint solid/dither fill over the book itself!)
      renderer.fillRect(bookX, bookY, bookWidth, bookHeight, false);
      renderer.drawRect(bookX, bookY, bookWidth, bookHeight, true);

      if (hasContinueReading) {
        const int notchDepth = bookmarkHeight / 3;
        const int centerX = bookmarkX + bookmarkWidth / 2;
        const int xPoints[5] = {bookmarkX, bookmarkX + bookmarkWidth, bookmarkX + bookmarkWidth, centerX, bookmarkX};
        const int yPoints[5] = {bookmarkY, bookmarkY, bookmarkY + bookmarkHeight, bookmarkY + bookmarkHeight - notchDepth,
                                bookmarkY + bookmarkHeight};
        renderer.fillPolygon(xPoints, yPoints, 5, true);

        // Display book icon + title & author clearly BELOW the top-right bookmark ribbon (zero overlap!)
        const int iconY = bookY + bookmarkHeight + 12;
        drawLucideIcon(renderer, icon_book_open_32, bookX + (bookWidth - 32) / 2, iconY, true);
        const int textPad = 12;
        const int textW = std::max(24, bookWidth - textPad * 2);
        const int titleFont = bookTitleFontFor(UI_10_FONT_ID, recentBooks[0].title.c_str());
        const auto tLines =
            renderer.wrappedText(titleFont, recentBooks[0].title.c_str(), textW, 4, EpdFontFamily::BOLD);
        int ty = iconY + 42 + cjkTopPad(renderer, titleFont, recentBooks[0].title.c_str());
        const int tlh = effectiveTextLineHeight(renderer, titleFont, recentBooks[0].title.c_str());
        for (const auto& l : tLines) {
          if (ty + tlh > bookY + bookHeight - 28) break;
          const int lw = renderer.getTextWidth(titleFont, l.c_str(), EpdFontFamily::BOLD);
          renderer.drawText(titleFont, bookX + (bookWidth - lw) / 2, ty, l.c_str(), true, EpdFontFamily::BOLD);
          ty += tlh + 3;
        }
        const int authPad = cjkTopPad(renderer, SMALL_FONT_ID, recentBooks[0].author.c_str());
        const int authLH = effectiveTextLineHeight(renderer, SMALL_FONT_ID, recentBooks[0].author.c_str());
        if (!recentBooks[0].author.empty() && ty + authPad + authLH + 6 < bookY + bookHeight - 8) {
          const auto aVis = renderer.truncatedText(SMALL_FONT_ID, recentBooks[0].author.c_str(), textW);
          const int aw = renderer.getTextWidth(SMALL_FONT_ID, aVis.c_str());
          renderer.drawText(SMALL_FONT_ID, bookX + (bookWidth - aw) / 2, ty + 6 + authPad, aVis.c_str(), true);
        }
      }
    }

    // Outer focus ring OUTSIDE the cover/book so selection NEVER blocks the book cover or title!
    if (bookSelected && hasContinueReading) {
      renderer.drawRect(bookX - 4, bookY - 4, bookWidth + 8, bookHeight + 8, true);
      renderer.drawRect(bookX - 3, bookY - 3, bookWidth + 6, bookHeight + 6, true);
    }
  }

  if (!hasContinueReading) {
    // No book to continue reading
    const int y =
        bookY + (bookHeight - renderer.getLineHeight(UI_12_FONT_ID) - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
    // Translations can be wider than the screen: cut them with an ellipsis.
    const int maxWidth = renderer.getScreenWidth() - 40;
    renderer.drawCenteredText(UI_12_FONT_ID, y,
                              renderer.truncatedText(UI_12_FONT_ID, tr(STR_NO_OPEN_BOOK), maxWidth).c_str());
    renderer.drawCenteredText(UI_10_FONT_ID, y + renderer.getLineHeight(UI_12_FONT_ID),
                              renderer.truncatedText(UI_10_FONT_ID, tr(STR_START_READING), maxWidth).c_str());
  } else {
    // Classic theme special: Retro 8-bit Pixel Hourglass + segmented block bar in the right margin.
    const int marginX = bookX + bookWidth + 12;
    const int marginW = (rect.x + rect.width) - marginX - 10;
    if (marginW >= 54) {
      constexpr uint16_t kHourglassFrame[13] = {
          0x01FF, 0x0082, 0x0082, 0x0044, 0x0044, 0x0028, 0x0010,
          0x0028, 0x0044, 0x0044, 0x0082, 0x0082, 0x01FF,
      };
      const float pct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 35.0f;
      const int hgScale = 3;
      const int hgW = 9 * hgScale;
      const int hgH = 13 * hgScale;
      const int hgX = marginX + (marginW - hgW) / 2;
      const int hgY = bookY + bookHeight / 2 - hgH / 2 - 18;
      // Clear right lane before drawing live sand & blocks
      renderer.fillRect(marginX, hgY - 4, marginW, hgH + 56, false);
      drawBitSprite(renderer, hgX, hgY, hgScale, kHourglassFrame, nullptr, nullptr, 9, 13, true);
      // Draining sand: top bulb empties as pct rises; bottom bulb fills
      const int topRows = std::clamp(static_cast<int>(((100.0f - pct) / 100.0f) * 4.0f + 0.4f), 0, 4);
      for (int r = 0; r < topRows; ++r) {
        const int rowIdx = 5 - r;  // rows 5..2
        const int halfW = (rowIdx <= 2) ? 3 : ((rowIdx <= 4) ? 2 : 1);
        renderer.fillRect(hgX + (4 - halfW + 1) * hgScale, hgY + rowIdx * hgScale, (halfW * 2 - 1) * hgScale, hgScale,
                          true);
      }
      const int botRows = std::clamp(static_cast<int>((pct / 100.0f) * 4.0f + 0.4f), 0, 4);
      for (int r = 0; r < botRows; ++r) {
        const int rowIdx = 11 - r;  // rows 11..8
        const int halfW = (rowIdx >= 10) ? 3 : ((rowIdx >= 8) ? 2 : 1);
        renderer.fillRect(hgX + (4 - halfW + 1) * hgScale, hgY + rowIdx * hgScale, (halfW * 2 - 1) * hgScale, hgScale,
                          true);
      }
      // 8-bit segmented block progress bar (5 blocks) + percentage readout
      const int barY = hgY + hgH + 10;
      const int blocks = 5;
      const int blockW = 8;
      const int blockGap = 2;
      const int totalBarW = blocks * blockW + (blocks - 1) * blockGap;
      const int barX = marginX + (marginW - totalBarW) / 2;
      const int filledBlocks = static_cast<int>((pct / 100.0f) * blocks + 0.5f);
      for (int b = 0; b < blocks; ++b) {
        const int bx = barX + b * (blockW + blockGap);
        if (b < filledBlocks) {
          renderer.fillRect(bx, barY, blockW, 7, true);
        } else {
          renderer.drawRect(bx, barY, blockW, 7, true);
        }
      }
      if (progressPercent >= 0.0f) {
        char pbuf[10];
        snprintf(pbuf, sizeof(pbuf), "%.0f%%", pct);
        const int pw = renderer.getTextWidth(SMALL_FONT_ID, pbuf);
        renderer.drawText(SMALL_FONT_ID, marginX + (marginW - pw) / 2, barY + 11, pbuf, true);
      }
    }
  }
}

int BaseTheme::getMenuRowHeight(const GfxRenderer&) const { return UITheme::getInstance().getMetrics().menuRowHeight; }

void BaseTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                               const std::function<const char*(int index)>& buttonLabel,
                               const std::function<UIIcon(int index)>& rowIcon) const {
  (void)rowIcon;
  if (buttonCount <= 0) return;
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Fit ALL Home buttons cleanly onto ONE page without scrolling or colliding with bottom hints.
  const int usableH = std::max(40, rect.height - metrics.verticalSpacing - 4);
  const int gap = std::min(metrics.menuSpacing,
                           buttonCount > 1 ? std::max(4, (usableH - buttonCount * 32) / (buttonCount - 1)) : 0);
  const int fittedH = (usableH - gap * std::max(0, buttonCount - 1)) / std::max(1, buttonCount);
  const int rowH = std::clamp(fittedH, 32, metrics.menuRowHeight);
  const int rowStep = rowH + gap;
  const int tileSidePadding = metrics.contentSidePadding;
  const int tileWidth = std::max(60, rect.width - tileSidePadding * 2);
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);

  for (int i = 0; i < buttonCount; ++i) {
    const int tileY = metrics.verticalSpacing + rect.y + i * rowStep;
    if (tileY + rowH > rect.y + rect.height + 2) break;

    const bool selected = selectedIndex == i;
    const Rect tileRect{rect.x + tileSidePadding, tileY, tileWidth, rowH};
    TouchRegistry::getInstance().add(buttonMenuTouchTarget(tileRect, rect, i == buttonCount - 1, gap), i,
                                     TouchRegistry::Item);

    if (selected) {
      renderer.fillRectDither(tileRect.x, tileY, tileWidth, rowH, Color::LightGray);
      renderer.drawRect(tileRect.x, tileY, tileWidth, rowH, true);
      renderer.drawRect(tileRect.x + 1, tileY + 1, tileWidth - 2, rowH - 2, true);
    } else {
      renderer.drawRect(tileRect.x, tileY, tileWidth, rowH, true);
    }

    const char* label = buttonLabel != nullptr ? buttonLabel(i) : "";
    if (!label) label = "";
    const auto style = selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const std::string visible = renderer.truncatedText(UI_10_FONT_ID, label, std::max(24, tileWidth - 16), style);
    const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, visible.c_str(), style);
    const int textX = tileRect.x + (tileWidth - textWidth) / 2;
    const int textY = tileY + (rowH - lineHeight) / 2;
    renderer.drawText(UI_10_FONT_ID, textX, textY, visible.c_str(), true, style);
  }
}

Rect BaseTheme::drawPopup(const GfxRenderer& renderer, const char* message) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int marginX = metrics.popupMarginX;
  const int marginY = metrics.popupMarginY;
  const int frameThickness = metrics.popupFrameThickness;
  const EpdFontFamily::Style popupFontFamily = metrics.popupTextBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  // Scale y position proportionally to screen height
  const int y = static_cast<int>(renderer.getScreenHeight() * metrics.popupTopOffsetRatio);
  // Long messages (translations especially) wrap onto up to three lines
  // instead of running off the screen.
  const int maxTextWidth = renderer.getScreenWidth() - 2 * (marginX + frameThickness + 8);
  const std::vector<std::string> lines = renderer.wrappedText(UI_12_FONT_ID, message, maxTextWidth, 3, popupFontFamily);
  int textWidth = 0;
  for (const auto& line : lines) {
    textWidth = std::max(textWidth, renderer.getTextWidth(UI_12_FONT_ID, line.c_str(), popupFontFamily));
  }
  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int textHeight = lineHeight * static_cast<int>(std::max<size_t>(1, lines.size()));
  const int w = textWidth + marginX * 2;
  const int h = textHeight + marginY * 2;
  const int x = (renderer.getScreenWidth() - w) / 2;

  const bool useRoundedPopup = metrics.popupCornerRadius > 0;
  if (useRoundedPopup) {
    renderer.fillRoundedRect(x - frameThickness, y - frameThickness, w + frameThickness * 2, h + frameThickness * 2,
                             metrics.popupCornerRadius + frameThickness, Color::White);
    renderer.fillRoundedRect(x, y, w, h, metrics.popupCornerRadius, Color::Black);
  } else {
    renderer.fillRect(x - frameThickness, y - frameThickness, w + frameThickness * 2, h + frameThickness * 2, true);
    renderer.fillRect(x, y, w, h, false);
  }

  const bool textBlack = useRoundedPopup ? metrics.popupTextInverted : true;
  int textY = y + marginY + metrics.popupTextBaselineOffsetY;
  for (const auto& line : lines) {
    const int lineWidth = renderer.getTextWidth(UI_12_FONT_ID, line.c_str(), popupFontFamily);
    renderer.drawText(UI_12_FONT_ID, x + (w - lineWidth) / 2, textY, line.c_str(), textBlack,
                      popupFontFamily);
    textY += lineHeight;
  }
  renderer.displayBuffer();
  return Rect{x, y, w, h};
}

void BaseTheme::fillPopupProgress(const GfxRenderer& renderer, const Rect& layout, const int progress) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int barHeight = metrics.popupProgressBarHeight;
  const int barWidth =
      std::max(0, layout.width - metrics.popupMarginX * 2);  // twice the margin in drawPopup to match text width
  const int barX = layout.x + (layout.width - barWidth) / 2;
  const int barY = layout.y + layout.height - metrics.popupMarginY / 2 - barHeight / 2 - 1;
  if (barWidth <= 0 || barHeight <= 0) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  const int scaledProgress = metrics.popupProgressClampPercent ? std::clamp(progress, 0, 100) : progress;
  const int fillWidth = barWidth * scaledProgress / 100;

  if (metrics.popupProgressDrawOutline) {
    renderer.drawRect(barX, barY, barWidth, barHeight, 1, metrics.popupProgressOutlineInverted);
  }
  if (fillWidth > 0) {
    renderer.fillRect(barX, barY, fillWidth, barHeight, metrics.popupProgressFillInverted);
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BaseTheme::drawStatusBar(GfxRenderer& renderer, const float bookProgress, const int currentPage,
                              const int pageCount, const char* title, const int paddingBottom, const int textYOffset,
                              const bool isPageBookmarked, const char* timeLeftLabel, const bool darkMode,
                              const float chapterProgressPercent, const int stableCurrentPage,
                              const int stablePageCount, const bool showProgress, const bool pageCountEstimated) const {
  const bool foregroundBlack = !darkMode;
  auto metrics = UITheme::getInstance().getMetrics();
  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);
  const auto statusBar = SETTINGS.statusBarSpec();
  const bool showStatusBarTextLane = statusBar.textLaneVisible(halClock.isAvailable());

  // Draw Progress Text
  const auto screenHeight = renderer.getScreenHeight();
  auto textY = screenHeight - UITheme::getInstance().getStatusBarHeight() - orientedMarginBottom - paddingBottom - 4;
  int progressTextWidth = 0;

  const bool showStablePageNumbers = statusBar.showStablePageNumbers && stableCurrentPage > 0 && stablePageCount > 0;
  if (showProgress && (statusBar.showBookProgressPercent || statusBar.showChapterPageCount || showStablePageNumbers)) {
    // Right aligned text for progress counter
    char progressStr[48];
    const int percentageDecimals =
        SETTINGS.statusBarBookPercentageFormat < CrossPointSettings::BOOK_PERCENTAGE_FORMAT_COUNT
            ? SETTINGS.statusBarBookPercentageFormat
            : CrossPointSettings::BOOK_PERCENTAGE_WHOLE;
    // Draw the estimate marker separately so it is legible on lower-PPI displays.
    const bool showEstimate = pageCountEstimated && statusBar.showChapterPageCount;

    if (statusBar.showChapterPageCount && showStablePageNumbers && statusBar.showBookProgressPercent) {
      snprintf(progressStr, sizeof(progressStr), "%d/%d  %d/%d  %.*f%%", currentPage, pageCount, stableCurrentPage,
               stablePageCount, percentageDecimals, bookProgress);
    } else if (statusBar.showChapterPageCount && showStablePageNumbers) {
      snprintf(progressStr, sizeof(progressStr), "%d/%d  %d/%d", currentPage, pageCount, stableCurrentPage,
               stablePageCount);
    } else if (statusBar.showChapterPageCount && statusBar.showBookProgressPercent) {
      snprintf(progressStr, sizeof(progressStr), "%d/%d  %.*f%%", currentPage, pageCount, percentageDecimals,
               bookProgress);
    } else if (showStablePageNumbers && statusBar.showBookProgressPercent) {
      snprintf(progressStr, sizeof(progressStr), "%d/%d  %.*f%%", stableCurrentPage, stablePageCount,
               percentageDecimals, bookProgress);
    } else if (statusBar.showBookProgressPercent) {
      snprintf(progressStr, sizeof(progressStr), "%.*f%%", percentageDecimals, bookProgress);
    } else if (showStablePageNumbers) {
      snprintf(progressStr, sizeof(progressStr), "%d/%d", stableCurrentPage, stablePageCount);
    } else {
      snprintf(progressStr, sizeof(progressStr), "%d/%d", currentPage, pageCount);
    }

    progressTextWidth = renderer.getTextWidth(SMALL_FONT_ID, progressStr);
    const int estimateWidth = showEstimate ? renderer.getTextWidth(UI_10_FONT_ID, "~") : 0;
    constexpr int estimateGap = 2;
    const int estimateSpacing = showEstimate ? estimateGap : 0;
    const int progressX = renderer.getScreenWidth() - metrics.statusBarHorizontalMargin - orientedMarginRight -
                          estimateWidth - estimateSpacing - progressTextWidth;
    if (showEstimate) {
      const int estimateY = textY + (renderer.getLineHeight(SMALL_FONT_ID) - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
      renderer.drawText(UI_10_FONT_ID, progressX, estimateY, "~");
    }
    renderer.drawText(SMALL_FONT_ID, progressX + estimateWidth + estimateSpacing, textY, progressStr);
    progressTextWidth += estimateWidth + estimateSpacing;
  }

  // Draw Progress Bar
  if (showProgress && statusBar.showsProgressBar()) {
    const int progressBarMaxWidth = renderer.getScreenWidth() - orientedMarginLeft - orientedMarginRight;
    const int progressBarY =
        renderer.getScreenHeight() - orientedMarginBottom - statusBar.progressBarHeightPx - paddingBottom;
    size_t progress;
    if (statusBar.progressBarMode == CrossPointSettings::STATUS_BAR_PROGRESS_BAR::BOOK_PROGRESS) {
      progress = static_cast<size_t>(bookProgress);
    } else if (chapterProgressPercent >= 0.0f) {
      progress = static_cast<size_t>(std::clamp(chapterProgressPercent, 0.0f, 100.0f));
    } else {
      // Chapter progress
      progress = (pageCount > 0) ? (static_cast<float>(currentPage) / pageCount) * 100 : 0;
    }
    const int barWidth = progressBarMaxWidth * progress / 100;
    renderer.fillRect(orientedMarginLeft, progressBarY, barWidth, statusBar.progressBarHeightPx, foregroundBlack);
  }

  // Bookmark icon: drawn at the far left of the status bar when the current page is bookmarked.
  // Battery (and future left-side indicators) are offset to the right of it.
  static constexpr int bmIconW = 9;
  static constexpr int bmIconH = 14;
  static constexpr int bmIconGap = 4;
  static constexpr int bmNotchDepth = 5;
  static constexpr int statusItemGap = 8;
  const int leftClusterX = metrics.statusBarHorizontalMargin + orientedMarginLeft + 1;
  const bool showBookmark = showStatusBarTextLane && isPageBookmarked;
  const int bmTotalWidth = showBookmark ? (bmIconW + bmIconGap) : 0;

  if (showBookmark) {
    const int bmX = leftClusterX;
    // +5 compensates for the battery nub drawn above the rect origin by drawBatteryLeft,
    // which shifts the battery body's visual center below the mathematical rect center.
    const int bmY = textY + (metrics.batteryHeight - bmIconH) / 2 + 5;
    renderer.fillRect(bmX, bmY, bmIconW, bmIconH, foregroundBlack);
    const int xNotch[3] = {bmX, bmX + bmIconW, bmX + bmIconW / 2};
    const int yNotch[3] = {bmY + bmIconH, bmY + bmIconH, bmY + bmIconH - bmNotchDepth};
    renderer.fillPolygon(xNotch, yNotch, 3, darkMode);
  }

  // Draw Battery
  const bool showBatteryPercentage = statusBar.showBatteryPercent;
  int leftClusterWidth = bmTotalWidth;
  if (statusBar.showBattery) {
    GUI.drawBatteryLeft(renderer, Rect{leftClusterX + bmTotalWidth, textY, metrics.batteryWidth, metrics.batteryHeight},
                        showBatteryPercentage, foregroundBlack);
    int batteryWidth = metrics.batteryWidth;
    if (showBatteryPercentage) {
      char batteryPercent[8];
      snprintf(batteryPercent, sizeof(batteryPercent), "%u%%",
               static_cast<unsigned>(powerManager.getBatteryPercentage()));
      batteryWidth += batteryPercentSpacing + renderer.getTextWidth(SMALL_FONT_ID, batteryPercent);
    }
    leftClusterWidth += batteryWidth;
  }

  const bool hasTimeLeftLabel = timeLeftLabel != nullptr && timeLeftLabel[0] != '\0';
  if (hasTimeLeftLabel) {
    const bool hasLeftItem = leftClusterWidth > 0;
    const int timeLeftX = leftClusterX + leftClusterWidth + (hasLeftItem ? statusItemGap : 0);
    renderer.drawText(SMALL_FONT_ID, timeLeftX, textY, timeLeftLabel, foregroundBlack);
    const int timeLeftWidth = renderer.getTextWidth(SMALL_FONT_ID, timeLeftLabel);
    leftClusterWidth += (hasLeftItem ? statusItemGap : 0) + timeLeftWidth;
  }

  // Draw Title
  if (title && title[0] != '\0') {
    textY -= textYOffset;
    // Centered chapter title text
    // Page width minus existing content with 30px padding on each side
    const int rendererableScreenWidth =
        renderer.getScreenWidth() - (metrics.statusBarHorizontalMargin * 2) - orientedMarginLeft - orientedMarginRight;

    const int titleMarginLeft = leftClusterWidth + 30;
    const int titleMarginRight = progressTextWidth + 30;

    // Attempt to center title on the screen, but if title is too wide then later we will center it within the
    // available space.
    int titleMarginLeftAdjusted = std::max(titleMarginLeft, titleMarginRight);
    int availableTitleSpace = rendererableScreenWidth - 2 * titleMarginLeftAdjusted;

    int titleWidth;
    titleWidth = renderer.getTextWidth(SMALL_FONT_ID, title);
    if (titleWidth > availableTitleSpace) {
      // Not enough space to center on the screen, center it within the remaining space instead
      availableTitleSpace = rendererableScreenWidth - titleMarginLeft - titleMarginRight;
      titleMarginLeftAdjusted = titleMarginLeft;
    }
    // Only the overflow path needs storage, and it must outlive the drawText below.
    std::string truncated;
    if (titleWidth > availableTitleSpace) {
      truncated = renderer.truncatedText(SMALL_FONT_ID, title, availableTitleSpace);
      title = truncated.c_str();
      titleWidth = renderer.getTextWidth(SMALL_FONT_ID, title);
    }

    renderer.drawText(SMALL_FONT_ID,
                      titleMarginLeftAdjusted + metrics.statusBarHorizontalMargin + orientedMarginLeft +
                          (availableTitleSpace - titleWidth) / 2,
                      textY, title, foregroundBlack);
  }
}

void BaseTheme::drawTopStatusBarClock(const GfxRenderer& renderer, int topY, const char* previewTime,
                                      const bool readerContext, const int textYOffset, const bool darkMode,
                                      const bool forceVisible) const {
  if (!forceVisible &&
      !(readerContext ? SETTINGS.shouldShowClockInReader() : SETTINGS.shouldShowClockOutsideReader())) {
    return;
  }

  char timeBuf[9];
  const char* timeText = previewTime;
  if (timeText == nullptr) {
    if (!halClock.isAvailable()) {
      return;
    }
    if (!halClock.formatTime(timeBuf, sizeof(timeBuf), SETTINGS.clockUtcOffsetQ, SETTINGS.clockFormat == 1)) {
      return;
    }
    timeText = timeBuf;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int statusBarHeight = std::max(UITheme::getStatusBarHeight(), metrics.statusBarVerticalMargin);
  if (statusBarHeight <= 0) {
    return;
  }

  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);
  (void)orientedMarginRight;
  (void)orientedMarginBottom;
  (void)orientedMarginLeft;

  const int textWidth = renderer.getTextWidth(SMALL_FONT_ID, timeText);
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const int textX = (renderer.getScreenWidth() - textWidth) / 2;
  const int effectiveTextYOffset = textYOffset + UITheme::getTopStatusBarInset(renderer) +
                                   (readerContext ? homeHeaderClockTextYOffset(renderer) : 0);
  const int baseTopY = topY >= 0 ? topY : orientedMarginTop + metrics.topPadding;
  const int textY = baseTopY + (statusBarHeight - lineHeight) / 2 + effectiveTextYOffset;
  renderer.drawText(SMALL_FONT_ID, textX, textY, timeText, !darkMode);
}

void BaseTheme::drawTopStatusOwnerName(const GfxRenderer& renderer, const int rowY, const int rightEdgeX,
                                       const bool darkMode) {
  const char* rawName = SETTINGS.statusBarName;
  if (rawName == nullptr || rawName[0] == '\0') {
    return;
  }
  // Keep cleanly to the right of the centered status-bar clock lane.
  const int minSafeX = renderer.getScreenWidth() / 2 + 34;
  const int maxW = rightEdgeX - minSafeX;
  if (maxW < 16) {
    return;
  }
  const std::string visible = renderer.truncatedText(SMALL_FONT_ID, rawName, maxW, EpdFontFamily::BOLD);
  if (visible.empty()) {
    return;
  }
  const int nameW = renderer.getTextWidth(SMALL_FONT_ID, visible.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, rightEdgeX - nameW, rowY, visible.c_str(), !darkMode, EpdFontFamily::BOLD);
}

void BaseTheme::drawBitSprite(const GfxRenderer& renderer, const int x, const int y, const int scale,
                              const uint16_t* blackMask, const uint16_t* grayMask, const uint16_t* whiteMask,
                              const int w, const int h, const bool black) {
  for (int r = 0; r < h; ++r) {
    const uint16_t bm = blackMask ? blackMask[r] : 0;
    const uint16_t gm = grayMask ? grayMask[r] : 0;
    const uint16_t wm = whiteMask ? whiteMask[r] : 0;
    for (int c = 0; c < w; ++c) {
      const uint16_t bit = static_cast<uint16_t>(1u << (w - 1 - c));
      const int px = x + c * scale;
      const int py = y + r * scale;
      if (bm & bit) {
        renderer.fillRect(px, py, scale, scale, black);
      } else if (wm & bit) {
        renderer.fillRect(px, py, scale, scale, !black);
      } else if (gm & bit) {
        renderer.fillRect(px, py, scale, scale, !black);
        for (int dy = 0; dy < scale; ++dy) {
          for (int dx = 0; dx < scale; ++dx) {
            if (((px + dx + py + dy) & 1) == 0) {
              renderer.drawPixel(px + dx, py + dy, black);
            }
          }
        }
      }
    }
  }
}

void BaseTheme::drawMonoImage(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                              const uint8_t* data, const bool black) {
  if (!data || w <= 0 || h <= 0) return;
  const int rowBytes = (w + 7) >> 3;
  for (int row = 0; row < h; ++row) {
    const uint8_t* src = data + row * rowBytes;
    const int py = y + row;
    for (int col = 0; col < w; ++col) {
      const uint8_t b = src[col >> 3];
      if (!b) {
        col |= 7;  // Fast-skip 8 white pixels at once
        continue;
      }
      if (b & (0x80u >> (col & 7))) {
        renderer.drawPixel(x + col, py, black);
      }
    }
  }
}

void BaseTheme::drawMonoImageRle(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                                 const uint8_t* rleData, const size_t rleLen, const bool black) {
  if (!rleData || rleLen == 0 || w <= 0 || h <= 0) return;
  const int rowBytes = (w + 7) >> 3;
  const int totalBytes = rowBytes * h;
  int outIdx = 0;
  size_t i = 0;
  auto emitByte = [&](uint8_t b) {
    if (outIdx >= totalBytes) return;
    if (b) {
      const int row = outIdx / rowBytes;
      const int colBase = (outIdx % rowBytes) << 3;
      const int py = y + row;
      for (int bit = 0; bit < 8 && colBase + bit < w; ++bit) {
        if (b & (0x80u >> bit)) renderer.drawPixel(x + colBase + bit, py, black);
      }
    }
    ++outIdx;
  };
  while (i < rleLen && outIdx < totalBytes) {
    const uint8_t ctrl = rleData[i++];
    if (ctrl < 128) {
      const int count = ctrl + 1;
      for (int k = 0; k < count && i < rleLen; ++k) emitByte(rleData[i++]);
    } else {
      if (i >= rleLen) break;
      const int count = (ctrl - 128) + 3;
      const uint8_t val = rleData[i++];
      for (int k = 0; k < count; ++k) emitByte(val);
    }
  }
}

void BaseTheme::drawRibbonBookmark(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                                   const bool black) {
  const int notch = std::max(4, w / 2);
  const int cx = x + w / 2;
  const int polyX[5] = {x, x + w, x + w, cx, x};
  const int polyY[5] = {y, y, y + h, y + h - notch, y + h};
  renderer.fillPolygon(polyX, polyY, 5, black);
}

void BaseTheme::drawPokeball(const GfxRenderer& renderer, const int cx, const int cy, const int r,
                             const bool topSolid) {
  if (r < 4) return;
  const int btnR = std::max(2, r / 3);
  for (int dy = -r; dy <= r; ++dy) {
    const int halfSpan = static_cast<int>(std::sqrt(static_cast<float>(r * r - dy * dy)) + 0.5f);
    for (int dx = -halfSpan; dx <= halfSpan; ++dx) {
      const int px = cx + dx;
      const int py = cy + dy;
      const bool onBorder = (dx == -halfSpan || dx == halfSpan || dy == -r || dy == r ||
                             (dx * dx + dy * dy) >= (r - 1) * (r - 1));
      const int d2 = dx * dx + dy * dy;
      if (d2 <= btnR * btnR) {
        // Inner center button (white fill + black border + tiny dot if r >= 6)
        const bool btnRing = d2 >= (btnR - 1) * (btnR - 1) || (r >= 7 && d2 == 0);
        renderer.drawPixel(px, py, btnRing);
      } else if (onBorder || dy == 0 || (r >= 7 && dy == -1)) {
        renderer.drawPixel(px, py, true);
      } else if (dy < 0) {
        renderer.drawPixel(px, py, topSolid || (((px + py) & 1) == 0));
      } else {
        renderer.drawPixel(px, py, false);
      }
    }
  }
}

void BaseTheme::drawRunningPikachu(const GfxRenderer& renderer, const int x, const int y, const int scale) {
  // Exact 72x49 clean pixel-art Running Pikachu (2-bit packed: 0=transparent, 1=white, 2=rosy cheek dither, 3=black)
  static constexpr int kPikaRunW = 72;
  static constexpr int kPikaRunH = 49;
  static constexpr int kBytesPerRow = kPikaRunW / 4;
  static constexpr uint8_t kPikaRun2Bit[882] = {
      0x3C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xFF, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x7F, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0xFC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0x57, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0x55, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0x55, 0x57, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0x55, 0x55, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xFC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0xF5, 0x55, 0x55, 0x57, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0xFF, 0xFF, 0xC0, 0x00, 0x00, 0x00, 0x00,
      0x35, 0x55, 0x55, 0x57, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xF7, 0xFF, 0x00, 0x00, 0x00, 0x00,
      0x3F, 0x55, 0x55, 0x57, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xFF, 0xF7, 0xFF, 0xFF, 0xC0, 0x00, 0x00, 0x00,
      0x3F, 0xFF, 0xFF, 0xDF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xF5, 0x55, 0xFF, 0xFC, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x03, 0xDF, 0xFC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0xF5, 0x55, 0x57, 0xFF, 0xFF, 0x00, 0x00,
      0x00, 0x00, 0x03, 0x5F, 0xFF, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x55, 0x55, 0x7D, 0x5F, 0xFC, 0x00,
      0x00, 0x00, 0x0F, 0x55, 0x5F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0xF5, 0x55, 0x55, 0x55, 0x7F, 0x00,
      0x00, 0x00, 0x0F, 0x55, 0x5F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xF5, 0x55, 0x55, 0x57, 0xC0,
      0x00, 0x00, 0x0F, 0xFF, 0xDF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFD, 0x55, 0x55, 0x57, 0xC0,
      0x00, 0x00, 0x00, 0x3F, 0xDF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD5, 0x55, 0x55, 0x55, 0x55, 0xC0,
      0x00, 0x00, 0x00, 0x00, 0xFC, 0x00, 0x00, 0x00, 0x00, 0x3F, 0xFF, 0xFD, 0x55, 0x55, 0x55, 0x55, 0x55, 0x70,
      0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x3F, 0xFF, 0xFF, 0x55, 0x55, 0x55, 0x55, 0x55, 0xF5, 0x70,
      0x00, 0x00, 0x00, 0x03, 0xFF, 0xFF, 0x00, 0x03, 0xFF, 0xD7, 0xFF, 0x55, 0x55, 0x55, 0x55, 0x55, 0xF5, 0x70,
      0x00, 0x00, 0x00, 0x03, 0xFF, 0xFF, 0x00, 0x0F, 0xF5, 0x55, 0xFF, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFD, 0x70,
      0x00, 0x00, 0x00, 0x03, 0xFF, 0xFC, 0x00, 0xFF, 0xF5, 0x55, 0xFF, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFD, 0x5C,
      0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x7F, 0xF5, 0x55, 0xFF, 0x55, 0x55, 0x55, 0x55, 0x6A, 0xF5, 0x5F,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0xFD, 0x5F, 0xF5, 0x55, 0xFF, 0x55, 0x55, 0x55, 0x55, 0xAA, 0x95, 0x5F,
      0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xF5, 0x5F, 0xF5, 0x55, 0xFF, 0x55, 0x55, 0x55, 0x55, 0xAA, 0xA5, 0x5F,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0xD5, 0x57, 0xF5, 0x55, 0x7F, 0x55, 0x55, 0x55, 0x55, 0xAA, 0x95, 0x7F,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD5, 0x57, 0xF5, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x6A, 0x55, 0x5C,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xD5, 0x55, 0xF5, 0x55, 0x55, 0x55, 0x55, 0x55, 0xD5, 0x69, 0x55, 0x7C,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFF, 0x55, 0x55, 0xF0,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x7F, 0xF5, 0x5F, 0xC0,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFF, 0xFF, 0xF0,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x77, 0xF5, 0xFC,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFF, 0x70,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x5F, 0xC0,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x5F, 0xFD, 0x55, 0x55, 0x57, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0x57, 0xFF, 0x03, 0xF5, 0x55, 0x57, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x55, 0xFF, 0x00, 0x00, 0x0F, 0xFF, 0xFC, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x55, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x55, 0x55, 0x55, 0x7F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x35, 0x55, 0x55, 0x7F, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x03, 0xD5, 0x55, 0x55, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x03, 0xD7, 0xD5, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x0F, 0xDF, 0xFF, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x0F, 0x7C, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x0F, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x0F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x0F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x03, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  };
  const int s = std::max(1, scale);
  for (int r = 0; r < kPikaRunH; ++r) {
    const uint8_t* row = &kPikaRun2Bit[r * kBytesPerRow];
    const int py = y + r * s;
    for (int c = 0; c < kPikaRunW; ++c) {
      const uint8_t v = (row[c >> 2] >> (6 - ((c & 3) << 1))) & 0x03;
      if (v == 0) continue;
      const int px = x + c * s;
      if (v == 3) {
        if (s == 1) {
          renderer.drawPixel(px, py, true);
        } else {
          renderer.fillRect(px, py, s, s, true);
        }
      } else if (v == 1) {
        if (s == 1) {
          renderer.drawPixel(px, py, false);
        } else {
          renderer.fillRect(px, py, s, s, false);
        }
      } else {
        if (s == 1) {
          renderer.drawPixel(px, py, ((c + r) & 1) == 0);
        } else {
          renderer.fillRect(px, py, s, s, false);
          for (int dy = 0; dy < s; ++dy) {
            for (int dx = 0; dx < s; ++dx) {
              if (((px + dx + py + dy) & 1) == 0) {
                renderer.drawPixel(px + dx, py + dy, true);
              }
            }
          }
        }
      }
    }
  }
}

void BaseTheme::drawPikachuProgressTrack(const GfxRenderer& renderer, const int x, const int trackY, const int width,
                                         const float progressPercent, const int scale) {
  if (width < 80) return;
  const int s = std::max(1, scale);
  const float pct = std::clamp(progressPercent, 0.0f, 100.0f);
  const int ballR = 6;
  const int lineLeft = x + ballR + 4;
  const int lineRight = x + width - ballR - 4;
  const int lineW = std::max(24, lineRight - lineLeft);
  const int pikaW = 72 * s;
  const int pikaH = 49 * s;
  const int travelW = std::max(1, lineW - pikaW);
  const int pikaX = lineLeft + static_cast<int>((travelW * pct) / 100.0f);
  const int filledEnd = std::clamp(pikaX + pikaW / 2, lineLeft, lineRight);

  // Dashed future road ahead of Pikachu + bold solid track already run behind Pikachu
  for (int px = lineLeft; px < lineRight; px += 8) {
    renderer.fillRect(px, trackY, std::min(4, lineRight - px), 2, true);
  }
  if (filledEnd > lineLeft) {
    renderer.fillRect(lineLeft, trackY - 1, filledEnd - lineLeft, 3, true);
  }

  // Tiny Pokéballs at start and finish + clean midpoint tick (keeps Pokéballs tasteful & uncluttered)
  drawPokeball(renderer, x + ballR, trackY, ballR, true);
  if (lineW >= 180) {
    renderer.fillRect(lineLeft + lineW / 2 - 1, trackY - 3, 2, 7, true);
  }
  drawPokeball(renderer, x + width - ballR, trackY, ballR, pct >= 99.0f);

  // Larger Perler-bead Running Pikachu sprinting right on top of the progress line
  drawRunningPikachu(renderer, pikaX, trackY - pikaH + 2, s);
}

void BaseTheme::drawEdgeNavHints(const GfxRenderer& renderer, const char leftGlyph, const char rightGlyph,
                                 const int centerY) {
  if (gpio.hasTouch()) return;
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  // Slim bezel-hugging edge navigation hints so they NEVER cover Settings values, list text, or frames!
  constexpr int kTabW = 11;
  constexpr int kTabH = 38;
  constexpr int kEdgeMargin = 0;

  auto drawChevron = [&](int cx, int cy, char glyph) {
    if (glyph == '<') {
      for (int dx = 0; dx <= 1; ++dx) {
        renderer.drawLine(cx + 1 + dx, cy - 5, cx - 3 + dx, cy, true);
        renderer.drawLine(cx - 3 + dx, cy, cx + 1 + dx, cy + 5, true);
      }
    } else if (glyph == '>') {
      for (int dx = 0; dx <= 1; ++dx) {
        renderer.drawLine(cx - 1 - dx, cy - 5, cx + 3 - dx, cy, true);
        renderer.drawLine(cx + 3 - dx, cy, cx - 1 - dx, cy + 5, true);
      }
    } else if (glyph == '^') {
      for (int dy = 0; dy <= 1; ++dy) {
        renderer.drawLine(cx - 3, cy + 2 + dy, cx, cy - 2 + dy, true);
        renderer.drawLine(cx, cy - 2 + dy, cx + 3, cy + 2 + dy, true);
      }
    } else if (glyph == 'v') {
      for (int dy = 0; dy <= 1; ++dy) {
        renderer.drawLine(cx - 3, cy - 2 - dy, cx, cy + 2 - dy, true);
        renderer.drawLine(cx, cy + 2 - dy, cx + 3, cy - 2 - dy, true);
      }
    }
  };

  auto drawPill = [&](int x, int y, char glyph) {
    if (glyph == '\0') return;
    renderer.fillRoundedRect(x, y, kTabW, kTabH, 4, Color::White);
    renderer.drawRoundedRect(x, y, kTabW, kTabH, 1, 4, true);
    drawChevron(x + kTabW / 2, y + kTabH / 2, glyph);
  };

  if (deviceHasEdgeSideButtons(gpio)) {
    const int cy = centerY > 0 ? std::clamp(centerY, 64, screenH - 72) : 195;
    const int y = cy - kTabH / 2;
    drawPill(kEdgeMargin, y, leftGlyph);
    drawPill(screenW - kEdgeMargin - kTabW, y, rightGlyph);
  } else {
    const int rx = screenW - kEdgeMargin - kTabW;
    const int topY = centerY > 0 ? std::clamp(centerY - kTabH - 4, 64, screenH - 124) : 340;
    drawPill(rx, topY, leftGlyph);
    drawPill(rx, topY + kTabH + 8, rightGlyph);
  }
}

bool BaseTheme::consumeVersionGuideFlag(const char* markerPath) {
  if (markerPath == nullptr || markerPath[0] == '\0') return false;
  Storage.mkdir("/.crosspoint");
  std::string saved;
  {
    FsFile file;
    if (Storage.openFileForRead("GUIDE", markerPath, file)) {
      char buf[96] = {};
      const int n = file.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      file.close();
      if (n > 0) {
        buf[n] = '\0';
        saved = buf;
        while (!saved.empty() && (saved.back() == '\n' || saved.back() == '\r' || saved.back() == ' ')) {
          saved.pop_back();
        }
      }
    }
  }
  if (saved == CROSSINK_VERSION) {
    return false;
  }
  FsFile out;
  if (Storage.openFileForWrite("GUIDE", markerPath, out)) {
    out.write(reinterpret_cast<const uint8_t*>(CROSSINK_VERSION), strlen(CROSSINK_VERSION));
    out.close();
  }
  return true;
}

void BaseTheme::drawHelpText(const GfxRenderer& renderer, Rect rect, const char* label) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  auto truncatedLabel =
      renderer.truncatedText(SMALL_FONT_ID, label, rect.width - metrics.contentSidePadding * 2, EpdFontFamily::REGULAR);
  renderer.drawCenteredText(SMALL_FONT_ID, rect.y, truncatedLabel.c_str());
}

void BaseTheme::drawTextField(const GfxRenderer& renderer, Rect rect, const int textWidth, bool cursorMode,
                              int contentStartX, int contentWidth) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int lineY = rect.y + rect.height + lineHeight + metrics.verticalSpacing;
  const int thickness = cursorMode ? metrics.textFieldCursorThickness : metrics.textFieldNormalThickness;
  if (contentWidth > 0) {
    renderer.drawLine(rect.x + contentStartX, lineY,
                      rect.x + contentStartX + contentWidth + metrics.textFieldLineEndOffset, lineY, thickness, true);
  } else {
    const int lineW = textWidth + metrics.textFieldHorizontalPadding * 2;
    const int lineStart = rect.x + (rect.width - lineW) / 2;
    renderer.drawLine(lineStart, lineY, lineStart + lineW + metrics.textFieldLineEndOffset, lineY, thickness, true);
  }
}

void BaseTheme::drawOptionPopup(const GfxRenderer& renderer, const char* title, const std::vector<std::string>& options,
                                int selectedIndex, const bool showConfirmationFooter, const char* cancelLabel,
                                const char* saveLabel, const bool saveFocused, const int primaryOptionIndex,
                                const char* noteLabel, const char* noteBody, const std::vector<bool>& disabledOptions,
                                const int firstOptionIndex) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  const int optionFontId = uiScaleSpec().bodyFontId;
  const EpdFontFamily::Style optionStyle =
      metrics.optionPopupOptionFontBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;

#if CROSSINK_APP_CAP_TOUCH
  const bool touchActionStyle = gpio.hasTouch() && primaryOptionIndex >= 0 && options.size() == 2;
  const int itemSpacing = touchActionStyle ? TouchActionButtons::kDefaultGap : metrics.optionPopupItemSpacing;
#else
  const int itemSpacing = metrics.optionPopupItemSpacing;
#endif
  const int innerPadding = metrics.optionPopupInnerPadding;
  const int selectionHPadding = metrics.optionPopupSelectionHPadding;
  const int selectionVPadding = metrics.optionPopupSelectionVPadding;

  const int optionLineHeight = renderer.getLineHeight(optionFontId);
  const int titleLineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const bool hasNote = noteLabel && noteBody;
  const int noteLineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int noteHeight = hasNote ? noteLineHeight * 2 + metrics.optionPopupTitleGap : 0;
#if CROSSINK_APP_CAP_TOUCH
  const int rowHeight =
      touchActionStyle ? TouchActionButtons::kDefaultHeight : optionLineHeight + selectionVPadding * 2;
#else
  const int rowHeight = optionLineHeight + selectionVPadding * 2;
#endif

  int maxTextWidth = renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD);
  for (size_t i = 0; i < options.size(); ++i) {
    const auto& opt = options[i];
    const auto style = primaryOptionIndex == static_cast<int>(i) ? EpdFontFamily::BOLD : optionStyle;
    int w = renderer.getTextWidth(optionFontId, opt.c_str(), style);
    if (w > maxTextWidth) maxTextWidth = w;
  }
  if (hasNote) {
    const int noteLabelWidth = renderer.getTextWidth(UI_10_FONT_ID, noteLabel, EpdFontFamily::BOLD);
    const int noteBodyWidth = renderer.getTextWidth(UI_10_FONT_ID, noteBody);
    const int noteWidth = noteLabelWidth + renderer.getSpaceWidth(UI_10_FONT_ID) + noteBodyWidth;
    maxTextWidth = std::max(maxTextWidth, noteWidth);
  }

  const int optionCount = static_cast<int>(options.size());
  if (optionCount <= 0) {
    return;
  }

  constexpr int footerHeight = 56;
  const int footerSpace = showConfirmationFooter ? footerHeight : 0;
  const int maxDialogH =
      std::max(rowHeight + titleLineHeight + metrics.optionPopupTitleGap + noteHeight + innerPadding * 2 + footerSpace,
               pageHeight - metrics.buttonHintsHeight - metrics.optionPopupDialogSideMargin * 2);
  // Reserve the narrow scroll gutter up front. A wrapped title may reduce the
  // number of visible options, so deciding this after title layout would make
  // the draw and cached touch geometry disagree.
  const int dialogW = std::min((maxTextWidth + innerPadding * 2 + selectionHPadding * 2 + metrics.scrollBarWidth +
                                metrics.scrollBarRightOffset + selectionHPadding) *
                                   12 / 10,
                               pageWidth - metrics.optionPopupDialogSideMargin * 2);
  const int titleContentWidth = std::max(1, dialogW - innerPadding * 2);
  const int maxTitleLines =
      std::max(1, (maxDialogH - innerPadding * 2 - metrics.optionPopupTitleGap - noteHeight - rowHeight - footerSpace) /
                      titleLineHeight);
  const auto titleLines =
      renderer.wrappedText(UI_12_FONT_ID, title, titleContentWidth, maxTitleLines, EpdFontFamily::BOLD);
  const int titleHeight = static_cast<int>(titleLines.size()) * titleLineHeight;
  const int maxListHeight = std::max(
      rowHeight, maxDialogH - innerPadding * 2 - titleHeight - metrics.optionPopupTitleGap - noteHeight - footerSpace);
  const int rowStep = rowHeight + itemSpacing;
  const int maxVisibleOptions = std::max(1, std::min(optionCount, (maxListHeight + itemSpacing) / rowStep));
  const int safeSelectedIndex = std::clamp(selectedIndex, 0, optionCount - 1);
  const int centeredStart = std::clamp(safeSelectedIndex - maxVisibleOptions / 2, 0, optionCount - maxVisibleOptions);
  const int visibleStart =
      firstOptionIndex < 0 ? centeredStart : std::clamp(firstOptionIndex, 0, optionCount - maxVisibleOptions);
  const int visibleEnd = visibleStart + maxVisibleOptions;
  const int visibleCount = visibleEnd - visibleStart;
  const int listHeight = rowHeight * visibleCount + itemSpacing * (visibleCount - 1);
  const bool hasHiddenOptions = visibleCount < optionCount;
  const int scrollBarGutter =
      hasHiddenOptions ? metrics.scrollBarWidth + metrics.scrollBarRightOffset + selectionHPadding : 0;
  const int contentHeight = titleHeight + metrics.optionPopupTitleGap + noteHeight + listHeight;
  const int dialogH = contentHeight + innerPadding * 2 + footerSpace;
  const int dialogX = (pageWidth - dialogW) / 2;
  const int dialogY = (pageHeight - dialogH) / 2;

  const auto activeTheme = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  const int frameThickness = metrics.popupFrameThickness;
  const int frameRadius =
      (activeTheme == CrossPointSettings::UI_THEME::MARIO || activeTheme == CrossPointSettings::UI_THEME::PHOTO_ALBUM)
          ? 0
          : metrics.popupCornerRadius;

  // Deep per-theme popup chrome (comic/gallery offset shadows, 8-bit double frames, folio inset, collector header)
  if (activeTheme == CrossPointSettings::UI_THEME::ZEN || activeTheme == CrossPointSettings::UI_THEME::PHOTO_ALBUM) {
    renderer.fillRoundedRect(dialogX + 5, dialogY + 5, dialogW, dialogH, frameRadius, Color::Black);
  }
  if (frameRadius > 0) {
    renderer.fillRoundedRect(dialogX - frameThickness, dialogY - frameThickness, dialogW + frameThickness * 2,
                             dialogH + frameThickness * 2, frameRadius + frameThickness, Color::White);
    renderer.fillRoundedRect(dialogX, dialogY, dialogW, dialogH, frameRadius, Color::Black);
    renderer.fillRoundedRect(dialogX + frameThickness, dialogY + frameThickness, dialogW - frameThickness * 2,
                             dialogH - frameThickness * 2,
                             frameRadius - frameThickness > 0 ? frameRadius - frameThickness : 0, Color::White);
  } else {
    renderer.fillRect(dialogX - frameThickness, dialogY - frameThickness, dialogW + frameThickness * 2,
                      dialogH + frameThickness * 2, true);
    renderer.fillRect(dialogX, dialogY, dialogW, dialogH, false);
  }
  if (activeTheme == CrossPointSettings::UI_THEME::MARIO) {
    renderer.drawRect(dialogX + 4, dialogY + 4, dialogW - 8, dialogH - 8, true);
  } else if (activeTheme == CrossPointSettings::UI_THEME::BOOK) {
    renderer.drawRoundedRect(dialogX + 4, dialogY + 4, dialogW - 8, dialogH - 8, 1, std::max(0, frameRadius - 3), true);
  } else if (activeTheme == CrossPointSettings::UI_THEME::PIKACHU) {
    renderer.fillRectDither(dialogX + frameThickness + 1, dialogY + frameThickness + 1,
                            dialogW - frameThickness * 2 - 2, titleHeight + innerPadding + 4, Color::LightGray);
  }

  int y = dialogY + innerPadding;

  for (const auto& line : titleLines) {
    const int lineWidth = renderer.getTextWidth(UI_12_FONT_ID, line.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, dialogX + (dialogW - lineWidth) / 2, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += titleLineHeight;
  }

  if (metrics.optionPopupTitleSeparator || hasNote) {
    const int sepY = y + metrics.optionPopupTitleGap / 2;
    renderer.drawLine(dialogX + innerPadding, sepY, dialogX + dialogW - innerPadding, sepY, true);
  }

  y += metrics.optionPopupTitleGap;

  if (hasNote) {
    const int noteContentWidth = std::max(1, dialogW - innerPadding * 2);
    const std::string noteText = std::string(noteLabel) + " " + noteBody;
    const auto noteLines = renderer.wrappedText(UI_10_FONT_ID, noteText.c_str(), noteContentWidth, 2);
    const int labelWidth = renderer.getTextWidth(UI_10_FONT_ID, noteLabel, EpdFontFamily::BOLD);
    const int spaceWidth = renderer.getSpaceWidth(UI_10_FONT_ID);
    const std::string labelPrefix = std::string(noteLabel) + " ";
    for (size_t i = 0; i < noteLines.size(); ++i) {
      const auto& line = noteLines[i];
      if (i == 0 && (line == noteLabel || line.rfind(labelPrefix, 0) == 0)) {
        const std::string bodyLine = line.size() > labelPrefix.size() ? line.substr(labelPrefix.size()) : std::string();
        const int bodyWidth =
            bodyLine.empty() ? 0 : spaceWidth + renderer.getTextWidth(UI_10_FONT_ID, bodyLine.c_str());
        const int lineWidth = labelWidth + bodyWidth;
        const int noteX = dialogX + (dialogW - lineWidth) / 2;
        renderer.drawText(UI_10_FONT_ID, noteX, y, noteLabel, true, EpdFontFamily::BOLD);
        if (!bodyLine.empty()) {
          renderer.drawText(UI_10_FONT_ID, noteX + labelWidth + spaceWidth, y, bodyLine.c_str());
        }
      } else {
        const int lineWidth = renderer.getTextWidth(UI_10_FONT_ID, line.c_str());
        renderer.drawText(UI_10_FONT_ID, dialogX + (dialogW - lineWidth) / 2, y, line.c_str());
      }
      y += noteLineHeight;
    }
    while (noteLines.size() < 2) y += noteLineHeight;

    const int separatorY = y + metrics.optionPopupTitleGap / 2;
    renderer.drawLine(dialogX + innerPadding, separatorY, dialogX + dialogW - innerPadding, separatorY, true);
    y += metrics.optionPopupTitleGap;
  }

  const int itemRectX = dialogX + innerPadding;
  const int itemRectW = std::max(1, dialogW - innerPadding * 2 - scrollBarGutter);
  const int selectionRadius = metrics.optionPopupSelectionRadius;

  if (hasHiddenOptions) {
    const int scrollBarX = dialogX + dialogW - innerPadding - metrics.scrollBarRightOffset;
    const int scrollBarHeight = std::max(metrics.scrollBarWidth, (listHeight * visibleCount) / optionCount);
    const int scrollRange = std::max(0, listHeight - scrollBarHeight);
    const int scrollSteps = std::max(1, optionCount - visibleCount);
    const int scrollBarY = y + (scrollRange * visibleStart) / scrollSteps;
    renderer.drawLine(scrollBarX, y, scrollBarX, y + listHeight, true);
    renderer.fillRect(scrollBarX - metrics.scrollBarWidth, scrollBarY, metrics.scrollBarWidth, scrollBarHeight, true);
  }

#if CROSSINK_APP_CAP_TOUCH
  if (touchActionStyle && visibleCount == 2) {
    const auto actionLayout = TouchActionButtons::vertical(Rect{itemRectX, y, itemRectW, listHeight},
                                                           static_cast<uint8_t>(visibleCount), rowHeight, itemSpacing);
    const int primaryOffset = primaryOptionIndex - visibleStart;
    const int secondaryOffset = primaryOffset == 0 ? 1 : 0;
    const char* labels[] = {options[visibleStart + primaryOffset].c_str(),
                            options[visibleStart + secondaryOffset].c_str()};
    const int selectedVisualIndex = safeSelectedIndex == primaryOptionIndex ? 0 : 1;
    TouchActionButtons::draw(renderer, actionLayout, labels, 0, saveFocused ? -1 : selectedVisualIndex, optionFontId);
  } else
#endif
  {
    for (int visibleIndex = 0; visibleIndex < visibleCount; visibleIndex++) {
      const int optionIndex = visibleStart + visibleIndex;
      const int itemY = y + visibleIndex * (rowHeight + itemSpacing);
      const bool selected = !saveFocused && optionIndex == safeSelectedIndex;
      const bool disabled = optionIndex < static_cast<int>(disabledOptions.size()) && disabledOptions[optionIndex];
      const char* labelText = options[optionIndex].c_str();

      if (metrics.optionPopupDrawAllRows || selected || disabled) {
        // Uniform screen-friendly LightGray highlight across all themes (no heavy solid-black fill)
        const Color rowColor = (disabled || selected) ? Color::LightGray : Color::White;
        if (selectionRadius > 0) {
          renderer.fillRoundedRect(itemRectX, itemY, itemRectW, rowHeight, selectionRadius, rowColor);
          if (selected) {
            renderer.drawRoundedRect(itemRectX, itemY, itemRectW, rowHeight, 1, selectionRadius, true);
          }
        } else if (rowColor == Color::LightGray) {
          renderer.fillRectDither(itemRectX, itemY, itemRectW, rowHeight, Color::LightGray);
          if (selected) {
            renderer.drawRect(itemRectX, itemY, itemRectW, rowHeight, true);
          }
        } else {
          renderer.fillRect(itemRectX, itemY, itemRectW, rowHeight, false);
        }
      }

      const auto style = (selected || primaryOptionIndex == optionIndex) ? EpdFontFamily::BOLD : optionStyle;
      const int textW = renderer.getTextWidth(optionFontId, labelText, style);
      const int textY = itemY + (rowHeight - optionLineHeight) / 2;
      const int textX = itemRectX + (itemRectW - textW) / 2;
      // Dark text on white or LightGray keeps contrast crisp without wearing the e-ink panel.
      renderer.drawText(optionFontId, textX, textY, labelText, true, style);
    }
  }

  if (showConfirmationFooter) {
    const int footerY = dialogY + dialogH - footerHeight;
#if CROSSINK_APP_CAP_TOUCH
    const char* leftLabel = cancelLabel ? cancelLabel : "";
#endif
    const char* rightLabel = saveLabel ? saveLabel : "";
    // Button devices already map Back to cancel, so the on-screen action can
    // use the full footer width for Save.
    renderer.drawLine(dialogX, footerY, dialogX + dialogW, footerY, true);
    const int labelY = footerY + (footerHeight - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
#if CROSSINK_APP_CAP_TOUCH
    if (gpio.hasTouch()) {
      const int dividerX = dialogX + dialogW / 2;
      renderer.drawLine(dividerX, footerY, dividerX, dialogY + dialogH, true);
      if (saveFocused) renderer.fillRect(dividerX, footerY + 1, dialogX + dialogW - dividerX, footerHeight - 1, true);
      renderer.drawText(UI_12_FONT_ID, dialogX + (dialogW / 2 - renderer.getTextWidth(UI_12_FONT_ID, leftLabel)) / 2,
                        labelY, leftLabel, true, EpdFontFamily::REGULAR);
      renderer.drawText(UI_12_FONT_ID, dividerX + (dialogW / 2 - renderer.getTextWidth(UI_12_FONT_ID, rightLabel)) / 2,
                        labelY, rightLabel, !saveFocused, EpdFontFamily::BOLD);
    } else {
#endif
      if (saveFocused) renderer.fillRect(dialogX, footerY + 1, dialogW, footerHeight - 1, true);
      renderer.drawText(UI_12_FONT_ID, dialogX + (dialogW - renderer.getTextWidth(UI_12_FONT_ID, rightLabel)) / 2,
                        labelY, rightLabel, !saveFocused, EpdFontFamily::BOLD);
#if CROSSINK_APP_CAP_TOUCH
    }
#endif
  }
}

std::string BaseTheme::resolveBookCoverBmpPath(const RecentBook& book, const int preferredW, const int preferredH) {
  auto isValidExisting = [](const std::string& p) -> bool {
    return !p.empty() && p.find('[') == std::string::npos && Storage.exists(p.c_str());
  };

  std::string baseTmpl = book.coverBmpPath;
  const bool isEpub = !book.path.empty() && FsHelpers::hasEpubExtension(book.path);
  const bool isXtc = !book.path.empty() && FsHelpers::hasXtcExtension(book.path);
  const bool isTxt =
      !book.path.empty() && (FsHelpers::hasTxtExtension(book.path) || FsHelpers::hasMarkdownExtension(book.path));

  if (baseTmpl.empty() && !book.path.empty()) {
    if (isEpub) {
      baseTmpl = Epub(book.path, "/.crosspoint").getThumbBmpPath();
    } else if (isXtc) {
      baseTmpl = Xtc(book.path, "/.crosspoint").getThumbBmpPath();
    } else if (isTxt) {
      baseTmpl = Txt(book.path, "/.crosspoint").getCoverBmpPath();
    }
  }

  // 1) Exact preferred dimensions first (for both regular and EPUB adaptive _fit thumbs)
  if (!baseTmpl.empty()) {
    if (preferredW > 0 && preferredH > 0) {
      const std::string p = UITheme::getCoverThumbPath(baseTmpl, preferredW, preferredH);
      if (isValidExisting(p)) return p;
    }
    if (preferredH > 0) {
      const std::string p = UITheme::getCoverThumbPath(baseTmpl, preferredH);
      if (isValidExisting(p)) return p;
    }
  }

  // 2) EPUB adaptive _fit thumbnails & full covers (generated by Dashboard/Minimal themes & SleepCoverAssets!)
  if (isEpub) {
    const Epub epub(book.path, "/.crosspoint");
    if (preferredW > 0 && preferredH > 0) {
      const std::string p = epub.getAdaptiveThumbBmpPath(preferredW, preferredH);
      if (isValidExisting(p)) return p;
    }
    const std::string dashFit =
        epub.getAdaptiveThumbBmpPath(DashboardMetrics::homeCoverImageWidth, DashboardMetrics::homeCoverImageHeight);
    if (isValidExisting(dashFit)) return dashFit;
    const std::string minFit =
        epub.getAdaptiveThumbBmpPath(MinimalMetrics::homeCoverImageWidth, MinimalMetrics::homeCoverImageHeight);
    if (isValidExisting(minFit)) return minFit;
    const std::string fullCover = epub.getCoverBmpPath(false, false);
    if (isValidExisting(fullCover)) return fullCover;
    const std::string cropCover = epub.getCoverBmpPath(true, false);
    if (isValidExisting(cropCover)) return cropCover;
  } else if (isXtc) {
    const Xtc xtc(book.path, "/.crosspoint");
    const std::string fullCover = xtc.getCoverBmpPath();
    if (isValidExisting(fullCover)) return fullCover;
  } else if (isTxt) {
    const Txt txt(book.path, "/.crosspoint");
    const std::string fullCover = txt.getCoverBmpPath(false);
    if (isValidExisting(fullCover)) return fullCover;
  }

  // 3) Cross-theme cached thumbnails so switching UI themes shows real covers on frame 1
  if (!baseTmpl.empty()) {
    if (isValidExisting(baseTmpl)) return baseTmpl;
    const std::string dashThumb = UITheme::getCoverThumbPath(baseTmpl, DashboardMetrics::homeCoverImageWidth,
                                                             DashboardMetrics::homeCoverImageHeight);
    if (isValidExisting(dashThumb)) return dashThumb;
    const std::string minThumb =
        UITheme::getCoverThumbPath(baseTmpl, MinimalMetrics::homeCoverImageWidth, MinimalMetrics::homeCoverImageHeight);
    if (isValidExisting(minThumb)) return minThumb;
    static constexpr int kCommonHeights[] = {400, 300, 288, 250, 248, 240, 232, 224, 180};
    for (int h : kCommonHeights) {
      if (h == preferredH) continue;
      const std::string p = UITheme::getCoverThumbPath(baseTmpl, h);
      if (isValidExisting(p)) return p;
    }
  }

  return {};
}

void BaseTheme::drawBookCoverJacketFallback(const GfxRenderer& renderer, const RecentBook& book, const int x,
                                            const int y, const int w, const int h, const float /*progressPercent*/,
                                            const int cornerRadius) {
  if (w < 32 || h < 44) return;
  const int rad = std::clamp(cornerRadius, 0, 10);

  // Clean hardcover jacket surface + crisp border + left book-spine binding crease
  if (rad > 0) {
    renderer.fillRoundedRect(x, y, w, h, rad, Color::White);
    renderer.drawRoundedRect(x, y, w, h, 1, rad, true);
  } else {
    renderer.fillRect(x, y, w, h, false);
    renderer.drawRect(x, y, w, h, true);
  }
  const int spineOffset = w >= 110 ? 10 : (w >= 90 ? 7 : 5);
  renderer.fillRect(x + spineOffset, y + 6, 2, std::max(8, h - 12), true);
  renderer.drawLine(x + spineOffset + 4, y + 6, x + spineOffset + 4, y + h - 6, true);

  const int sidePad = w >= 100 ? 8 : 3;
  const int contentX = x + spineOffset + 5 + sidePad;
  const int contentW = std::max(28, (x + w - sidePad - 2) - contentX);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Top format tag (EPUB / XTC / TXT / MD / BOOK)
  const char* fmt = "BOOK";
  if (!book.path.empty()) {
    if (FsHelpers::hasEpubExtension(book.path)) {
      fmt = "EPUB";
    } else if (FsHelpers::hasXtcExtension(book.path)) {
      fmt = "XTC";
    } else if (FsHelpers::hasMarkdownExtension(book.path)) {
      fmt = "MD";
    } else if (FsHelpers::hasTxtExtension(book.path)) {
      fmt = "TXT";
    }
  }
  int topAreaY = y + 10;
  if (h >= 115) {
    const int fw = renderer.getTextWidth(SMALL_FONT_ID, fmt, EpdFontFamily::BOLD);
    const int pillW = std::min(contentW, fw + 12);
    const int pillH = smallLH + 4;
    const int pillX = contentX + (contentW - pillW) / 2;
    renderer.fillRoundedRect(pillX, topAreaY, pillW, pillH, pillH / 2, Color::LightGray);
    renderer.drawRoundedRect(pillX, topAreaY, pillW, pillH, 1, pillH / 2, true);
    renderer.drawText(SMALL_FONT_ID, pillX + (pillW - fw) / 2, topAreaY + 2, fmt, true, EpdFontFamily::BOLD);
    topAreaY += pillH + 10;
  }

  // Never draw duplicate progress % inside the jacket — each theme & sleep screen shows its own outer progress.
  const int botReserve = 10;
  const int midAvailH = std::max(24, (y + h - botReserve) - topAreaY);

  // Centered bold wrapped title + optional italic author (Japanese/Myanmar/English-safe top pad & line heights!)
  const int baseTitleFont = (w >= 145 && h >= 185) ? UI_12_FONT_ID : (w >= 96 ? UI_10_FONT_ID : SMALL_FONT_ID);
  const std::string titleStr = book.title.empty() ? "Untitled Book" : book.title;
  const int titleFont = bookTitleFontFor(baseTitleFont, titleStr.c_str());
  const int titleTopPad = cjkTopPad(renderer, titleFont, titleStr.c_str());
  const int titleLH = effectiveTextLineHeight(renderer, titleFont, titleStr.c_str());
  const int authTopPad = cjkTopPad(renderer, SMALL_FONT_ID, book.author.c_str());
  const int authLH = effectiveTextLineHeight(renderer, SMALL_FONT_ID, book.author.c_str());
  const int maxLines = h >= 180 ? 4 : (h >= 120 ? 3 : 2);
  const auto lines = renderer.wrappedText(titleFont, titleStr.c_str(), contentW, maxLines, EpdFontFamily::BOLD);
  const int titleBlockH = titleTopPad + static_cast<int>(lines.size()) * (titleLH + 2);
  const bool drawAuthor = !book.author.empty() && h >= 140 && (titleBlockH + authTopPad + authLH + 16 <= midAvailH);
  const int totalTextH = titleBlockH + (drawAuthor ? (authTopPad + authLH + 14) : 0);
  int ty = topAreaY + std::max(0, (midAvailH - totalTextH) / 2) + titleTopPad;

  for (const auto& l : lines) {
    if (ty + titleLH > y + h - botReserve) break;
    const int lw = renderer.getTextWidth(titleFont, l.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(titleFont, contentX + (contentW - lw) / 2, ty, l.c_str(), true, EpdFontFamily::BOLD);
    ty += titleLH + 2;
  }
  if (drawAuthor && ty + authTopPad + authLH + 8 <= y + h - botReserve) {
    renderer.drawLine(contentX + contentW / 4, ty + 2, contentX + (contentW * 3) / 4, ty + 2, true);
    const auto aVis = renderer.truncatedText(SMALL_FONT_ID, book.author.c_str(), contentW, EpdFontFamily::ITALIC);
    const int aw = renderer.getTextWidth(SMALL_FONT_ID, aVis.c_str(), EpdFontFamily::ITALIC);
    renderer.drawText(SMALL_FONT_ID, contentX + (contentW - aw) / 2, ty + 8 + authTopPad, aVis.c_str(), true,
                      EpdFontFamily::ITALIC);
  }
}

bool BaseTheme::containsCjkText(const char* text) {
  if (!text) return false;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(text);
  while (*p != '\0') {
    if ((p[0] & 0xF0) == 0xE0 && p[1] != '\0' && p[2] != '\0') {
      const uint32_t cp =
          ((static_cast<uint32_t>(p[0] & 0x0F)) << 12) | ((static_cast<uint32_t>(p[1] & 0x3F)) << 6) | (p[2] & 0x3F);
      if ((cp >= 0x3000 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF)) {
        return true;
      }
      p += 3;
    } else if ((p[0] & 0xE0) == 0xC0 && p[1] != '\0') {
      p += 2;
    } else if ((p[0] & 0xF8) == 0xF0 && p[1] != '\0' && p[2] != '\0' && p[3] != '\0') {
      p += 4;
    } else {
      ++p;
    }
  }
  return false;
}

bool BaseTheme::containsMyanmarText(const char* text) {
  if (!text) return false;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(text);
  while (*p != '\0') {
    if ((p[0] & 0xF0) == 0xE0 && p[1] != '\0' && p[2] != '\0') {
      const uint32_t cp =
          ((static_cast<uint32_t>(p[0] & 0x0F)) << 12) | ((static_cast<uint32_t>(p[1] & 0x3F)) << 6) | (p[2] & 0x3F);
      if ((cp >= 0x1000 && cp <= 0x109F) || (cp >= 0xAA60 && cp <= 0xAA7F)) {
        return true;
      }
      p += 3;
    } else if ((p[0] & 0xE0) == 0xC0 && p[1] != '\0') {
      p += 2;
    } else if ((p[0] & 0xF8) == 0xF0 && p[1] != '\0' && p[2] != '\0' && p[3] != '\0') {
      p += 4;
    } else {
      ++p;
    }
  }
  return false;
}

int BaseTheme::cjkTopPad(const GfxRenderer& renderer, const int fontId, const char* text) {
  if (containsCjkText(text)) {
    const int baseH = renderer.getLineHeight(fontId);
    const int cjkH = renderer.getLineHeight(JAPANESE_BUILTIN_FONT_ID);
    if (cjkH > baseH) {
      return std::min(10, (cjkH - baseH) + 3);
    }
    return 3;
  }
  if (containsMyanmarText(text)) {
    return (fontId == SMALL_FONT_ID) ? 4 : 2;
  }
  return 0;
}

int BaseTheme::effectiveTextLineHeight(const GfxRenderer& renderer, const int fontId, const char* text) {
  const int baseH = renderer.getLineHeight(fontId);
  if (containsCjkText(text)) {
    const int cjkH = renderer.getLineHeight(JAPANESE_BUILTIN_FONT_ID);
    return std::max(baseH, cjkH + 2);
  }
  if (containsMyanmarText(text)) {
    return baseH + 4;
  }
  return baseH;
}

int BaseTheme::bookTitleFontFor(const int preferredFontId, const char* title) {
  if (!containsCjkText(title)) return preferredFontId;
  // Use UI_10_FONT_ID for CJK titles so baseline ascender aligns harmoniously with 22px Japanese glyphs
  // instead of poking 10px above lines/borders like SMALL_FONT_ID does!
  if (preferredFontId == BITTER_14_FONT_ID || preferredFontId == BITTER_12_FONT_ID ||
      preferredFontId == UI_12_FONT_ID) {
    return UI_10_FONT_ID;
  }
  return preferredFontId;
}

uint16_t BaseTheme::bookDexNumber(const RecentBook& book) {
  const std::string& key = !book.path.empty() ? book.path : book.title;
  uint32_t h = 2166136261u;
  for (unsigned char c : key) {
    h ^= c;
    h *= 16777619u;
  }
  return static_cast<uint16_t>((h % 999u) + 1u);
}

bool BaseTheme::drawBitmapBwDithered(const GfxRenderer& renderer, const Bitmap& bitmap, const int x, const int y,
                                     const int maxWidth, const int maxHeight, const float cropX, const float cropY) {
  // Already 1-bit & uncropped: use fast native 1-bit path directly.
  if (bitmap.is1Bit() && cropX == 0.0f && cropY == 0.0f) {
    return renderer.drawBitmap(bitmap, x, y, maxWidth, maxHeight, 0.0f, 0.0f);
  }
  const int bmpW = bitmap.getWidth();
  const int bmpH = bitmap.getHeight();
  if (bmpW <= 0 || bmpH <= 0) return false;

  const int cropPixX = static_cast<int>(std::floor(bmpW * cropX / 2.0f));
  const int cropPixY = static_cast<int>(std::floor(bmpH * cropY / 2.0f));
  const float croppedW = (1.0f - cropX) * static_cast<float>(bmpW);
  const float croppedH = (1.0f - cropY) * static_cast<float>(bmpH);

  float scale = 1.0f;
  bool isScaled = false;
  bool hasBounds = false;
  float fitScale = 1.0f;
  if (maxWidth > 0 && croppedW > 0.0f) {
    fitScale = static_cast<float>(maxWidth) / croppedW;
    hasBounds = true;
  }
  if (maxHeight > 0 && croppedH > 0.0f) {
    const float hScale = static_cast<float>(maxHeight) / croppedH;
    fitScale = hasBounds ? std::min(fitScale, hScale) : hScale;
    hasBounds = true;
  }
  if (hasBounds && fitScale < 1.0f) {
    scale = fitScale;
    isScaled = true;
  }

  const int outputRowSize = (bmpW + 3) / 4;
  std::vector<uint8_t> outputRow(static_cast<size_t>(outputRowSize));
  std::vector<uint8_t> rowBuf(static_cast<size_t>(bitmap.getRowBytes()));

  static constexpr uint8_t kBayer4x4[4][4] = {
      {0, 8, 2, 10},
      {12, 4, 14, 6},
      {3, 11, 1, 9},
      {15, 7, 13, 5},
  };

  const int scrW = renderer.getScreenWidth();
  const int scrH = renderer.getScreenHeight();
  const bool is1Bit = bitmap.is1Bit();
  int lastScreenY = -999999;

  for (int bmpY = 0; bmpY < (bmpH - cropPixY); ++bmpY) {
    if (bitmap.readNextRow(outputRow.data(), rowBuf.data()) != BmpReaderError::Ok) {
      return false;
    }
    if (bmpY < cropPixY) continue;

    int screenY = -cropPixY + (bitmap.isTopDown() ? bmpY : bmpH - 1 - bmpY);
    if (isScaled) screenY = static_cast<int>(std::floor(screenY * scale));
    screenY += y;
    if (screenY < 0 || screenY >= scrH) continue;
    if (screenY == lastScreenY) continue;
    lastScreenY = screenY;

    const uint8_t* bayerRow = kBayer4x4[screenY & 3];
    int lastScreenX = -999999;
    for (int bmpX = cropPixX; bmpX < bmpW - cropPixX; ++bmpX) {
      int screenX = bmpX - cropPixX;
      if (isScaled) screenX = static_cast<int>(std::floor(screenX * scale));
      screenX += x;
      if (screenX >= scrW) break;
      if (screenX < 0 || screenX == lastScreenX) continue;
      lastScreenX = screenX;

      const uint8_t val = (outputRow[bmpX >> 2] >> (6 - ((bmpX & 3) * 2))) & 0x3;
      bool black = false;
      if (is1Bit) {
        black = (val < 3);
      } else if (val == 0) {
        black = true;
      } else if (val == 1) {
        black = (bayerRow[screenX & 3] < 11);  // ~69% Dark Gray
      } else if (val == 2) {
        black = (bayerRow[screenX & 3] < 5);  // ~31% Light Gray
      }
      renderer.drawPixel(screenX, screenY, black);
    }
  }
  return true;
}

bool BaseTheme::drawCenteredCoverBitmap(const GfxRenderer& renderer, const Bitmap& bitmap, const int frameX,
                                        const int frameY, const int frameW, const int frameH, const bool drawOutline,
                                        const int cornerRadius, const bool outsideLightGray, int* outDrawnW,
                                        int* outDrawnH) {
  const int bmpW = bitmap.getWidth();
  const int bmpH = bitmap.getHeight();
  if (bmpW <= 0 || bmpH <= 0 || frameW <= 0 || frameH <= 0) return false;

  // GfxRenderer::drawBitmap never upscales (scale <= 1.0f) and anchors at (x, y).
  // Compute the EXACT rendered pixel size and dead-center it inside (frameX, frameY, frameW, frameH)!
  const float scale = std::min(1.0f, std::min(static_cast<float>(frameW) / static_cast<float>(bmpW),
                                              static_cast<float>(frameH) / static_cast<float>(bmpH)));
  const int dw = std::max(1, std::min(frameW, static_cast<int>(std::floor(static_cast<float>(bmpW) * scale))));
  const int dh = std::max(1, std::min(frameH, static_cast<int>(std::floor(static_cast<float>(bmpH) * scale))));
  const int dx = frameX + (frameW - dw) / 2;
  const int dy = frameY + (frameH - dh) / 2;

  if (cornerRadius > 0) {
    renderer.fillRoundedRect(dx, dy, dw, dh, cornerRadius, Color::White);
  } else {
    renderer.fillRect(dx, dy, dw, dh, false);
  }
  drawBitmapBwDithered(renderer, bitmap, dx, dy, dw, dh);
  if (cornerRadius > 0) {
    renderer.maskRoundedRectOutsideCorners(dx, dy, dw, dh, cornerRadius,
                                           outsideLightGray ? Color::LightGray : Color::White);
    if (drawOutline) {
      renderer.drawRoundedRect(dx, dy, dw, dh, 1, cornerRadius, true);
    }
  } else if (drawOutline) {
    renderer.drawRect(dx, dy, dw, dh, true);
  }
  if (outDrawnW) *outDrawnW = dw;
  if (outDrawnH) *outDrawnH = dh;
  return true;
}
