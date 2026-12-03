#pragma once

#include "components/themes/lyra/LyraTheme.h"

namespace PhotoAlbumMetrics {
constexpr ThemeMetrics makeValues() {
  ThemeMetrics v = LyraMetrics::values;
  v.topPadding = 6;
  v.headerHeight = 68;
  v.headerUnderlineSize = 2;
  v.headerSidePadding = 20;
  v.headerBatterySide = 1;
  v.headerBatteryDetached = false;
  v.contentSidePadding = 20;
  v.listRowHeight = 40;
  v.listWithSubtitleRowHeight = 58;
  v.listRowGap = 6;
  v.listRowRadius = 3;
  v.listInset = 16;
  v.listSidePadding = 14;
  v.listSelectionStyle = 1;
  v.listScrollWidth = 3;
  v.menuRowHeight = 58;
  v.menuSpacing = 8;
  v.tabBarHeight = 46;
  v.tabBarAppearance = ThemeTabBarAppearance::BorderedText;
  v.homeTopPadding = 34;
  v.homeCoverHeight = 148;
  v.homeCoverTileHeight = 604;
  v.homeRecentBooksCount = 6;
  v.homeContinueReadingInMenu = false;
  v.homeMenuTopOffset = 6;
  v.popupCornerRadius = 4;
  v.popupFrameThickness = 2;
  v.optionPopupSelectionRadius = 3;
  v.optionPopupSelectionLight = true;
  return v;
}

constexpr ThemeMetrics values = makeValues();
}  // namespace PhotoAlbumMetrics

class PhotoAlbumTheme : public LyraTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool readerContext = false) const override;
  void drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                           int selectorIndex, bool& coverRendered, bool& coverBufferStored, bool& bufferRestored,
                           const std::function<bool()>& storeCoverBuffer, const BookReadingStats* stats = nullptr,
                           float progressPercent = -1.0f, const GlobalReadingStats* globalStats = nullptr,
                           const char* currentChapterTitle = nullptr) const override;
  void drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                      const std::function<const char*(int index)>& buttonLabel,
                      const std::function<UIIcon(int index)>& rowIcon) const override;

 private:
  mutable int lastCardIndex = -1;
};
