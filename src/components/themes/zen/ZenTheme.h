#pragma once

#include "components/themes/lyra/LyraTheme.h"

namespace ZenMetrics {
constexpr ThemeMetrics makeValues() {
  ThemeMetrics v = LyraMetrics::values;
  v.topPadding = 6;
  v.headerHeight = 72;
  v.headerUnderlineSize = 1;
  v.headerSidePadding = 20;
  v.headerBatterySide = 1;
  v.headerBatteryDetached = false;
  v.contentSidePadding = 20;
  v.listRowHeight = 38;
  v.listWithSubtitleRowHeight = 58;
  v.listRowGap = 6;
  v.listRowRadius = 6;
  v.listInset = 18;
  v.listSidePadding = 14;
  v.listSelectionStyle = 0;
  v.listScrollWidth = 3;
  v.menuRowHeight = 84;
  v.menuSpacing = 14;
  v.tabBarHeight = 46;
  v.tabBarAppearance = ThemeTabBarAppearance::BorderedText;
  v.homeTopPadding = 34;
  v.homeCoverHeight = 296;
  v.homeCoverTileHeight = 356;
  v.homeRecentBooksCount = 1;
  v.homeContinueReadingInMenu = false;
  v.homeMenuTopOffset = 16;
  v.popupCornerRadius = 8;
  v.popupFrameThickness = 2;
  v.optionPopupSelectionRadius = 6;
  v.optionPopupSelectionLight = true;
  return v;
}

constexpr ThemeMetrics values = makeValues();
}  // namespace ZenMetrics

class ZenTheme : public LyraTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool readerContext = false) const override;
  void drawTabBar(const GfxRenderer& renderer, Rect rect, const std::vector<TabInfo>& tabs,
                  bool selected) const override;
  void drawList(const GfxRenderer& renderer, Rect rect, int itemCount, int selectedIndex,
                const std::function<std::string(int index)>& rowTitle,
                const std::function<std::string(int index)>& rowSubtitle,
                const std::function<UIIcon(int index)>& rowIcon, const std::function<std::string(int index)>& rowValue,
                bool highlightValue, const std::function<bool(int index)>& rowDimmed = nullptr,
                const std::function<bool(int index)>& isHeader = nullptr, int rowHeightScale = 1,
                bool showSelection = true) const override;
  void drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                           int selectorIndex, bool& coverRendered, bool& coverBufferStored, bool& bufferRestored,
                           const std::function<bool()>& storeCoverBuffer, const BookReadingStats* stats = nullptr,
                           float progressPercent = -1.0f, const GlobalReadingStats* globalStats = nullptr,
                           const char* currentChapterTitle = nullptr) const override;
  void drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                      const std::function<const char*(int index)>& buttonLabel,
                      const std::function<UIIcon(int index)>& rowIcon) const override;

 private:
  mutable int lastCoverWidth = 0;
};
