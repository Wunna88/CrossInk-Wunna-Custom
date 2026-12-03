#pragma once

#include "components/themes/lyra/LyraTheme.h"

namespace IpodMetrics {
constexpr ThemeMetrics makeValues() {
  ThemeMetrics v = LyraMetrics::values;
  v.topPadding = 6;
  v.headerHeight = 68;
  v.headerUnderlineSize = 2;
  v.headerSidePadding = 20;
  v.headerBatterySide = 1;
  v.headerBatteryDetached = false;
  v.contentSidePadding = 10;
  v.listRowHeight = 36;
  v.listWithSubtitleRowHeight = 52;
  v.listRowGap = 4;
  v.listRowRadius = 6;
  v.listInset = 4;
  v.listSidePadding = 8;
  v.listSelectionStyle = 1;
  v.listScrollWidth = 3;
  v.menuRowHeight = 38;
  v.menuSpacing = 4;
  v.tabBarHeight = 34;
  v.tabBarAppearance = ThemeTabBarAppearance::Pill;
  v.homeTopPadding = 34;
  v.homeCoverHeight = 220;
  v.homeCoverTileHeight = 424;
  v.homeRecentBooksCount = 5;
  v.homeContinueReadingInMenu = false;
  v.homeMenuTopOffset = 8;
  v.popupCornerRadius = 10;
  v.popupFrameThickness = 2;
  v.optionPopupSelectionRadius = 8;
  v.optionPopupSelectionLight = true;
  return v;
}

constexpr ThemeMetrics values = makeValues();
}  // namespace IpodMetrics

class IpodTheme : public LyraTheme {
 public:
  // Authentic iPod Classic full-system split-screen helpers (used by non-reader sub-screens until a book is opened)
  static bool isIpodThemeActive();
  static void setHomeSelectedMenu(UIIcon icon, const char* label);
  static void setHomeBookFocus(bool focused);
  static Rect deviceBodyRect(const GfxRenderer& renderer);
  static Rect lcdRect(const GfxRenderer& renderer);
  static Rect clickWheelRect(const GfxRenderer& renderer);
  static Rect rightPaneContentRect(const GfxRenderer& renderer);
  static void drawSubscreenShell(const GfxRenderer& renderer, UIIcon activeLeftIcon, const char* rightTitle,
                                 const char* rightBadge = nullptr);
  // Draws a compact single-line iPod list directly inside the Right LCD Pane matching the Home preview 1:1 (zero reform!)
  static void drawCompactListPane(const GfxRenderer& renderer, int itemCount, int selectedIndex, int& topIndex,
                                  int& visibleRowsOut, const std::function<std::string(int)>& leftLabel,
                                  const std::function<std::string(int)>& rightBadge, const char* emptyMsg = nullptr);
  static void drawBookNowPlayingPane(const GfxRenderer& renderer, const RecentBook& book,
                                     const BookReadingStats* stats, float progressPercent,
                                     const GlobalReadingStats* globalStats = nullptr,
                                     const char* headerLeft = nullptr);

  void drawOptionPopup(const GfxRenderer& renderer, const char* title, const std::vector<std::string>& options,
                       int selectedIndex, bool showConfirmationFooter = false, const char* cancelLabel = nullptr,
                       const char* saveLabel = nullptr, bool saveFocused = false, int primaryOptionIndex = -1,
                       const char* noteLabel = nullptr, const char* noteBody = nullptr,
                       const std::vector<bool>& disabledOptions = {}, int firstOptionIndex = -1) const override;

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
  mutable int lastRightPaneMode = -1;
};
