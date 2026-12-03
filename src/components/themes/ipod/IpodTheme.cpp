#include "IpodTheme.h"

#include <Bitmap.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "activities/reader/BookReadingStats.h"
#include "activities/reader/GlobalReadingStats.h"
#include "components/TouchRegistry.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"

namespace {
UIIcon gHomeSelectedIcon = UIIcon::Folder;
char gHomeSelectedLabel[40] = {};
bool gHomeBookFocused = false;
constexpr int kMaxIpodMenuItems = 8;
UIIcon gHomeMenuIcons[kMaxIpodMenuItems] = {
    UIIcon::Folder, UIIcon::Recent, UIIcon::Library, UIIcon::Chart, UIIcon::Transfer, UIIcon::Settings,
};
int gHomeMenuCount = 6;

const char* ipodMenuLabelForIcon(UIIcon icon) {
  switch (icon) {
    case UIIcon::Folder: return "Files";
    case UIIcon::Recent: return "Recents";
    case UIIcon::Library: return "Library";
    case UIIcon::Chart: return "Stats";
    case UIIcon::BookmarkIcon: return "Bookmarks";
    case UIIcon::Transfer: return "Transfer";
    case UIIcon::Settings: return "Settings";
    default: return "Menu";
  }
}

// Shared Classic iPod 6th/7th-gen split-screen geometry so Home AND all non-reader sub-screens align pixel-perfectly.
struct IpodLayout {
  int bodyX, bodyY, bodyW, bodyH;
  int lcdX, lcdY, lcdW, lcdH;
  int splitX;
  int headerH;
  int menuX, menuY, menuW, menuH;
  int artX, artY, artW, artH;
};

IpodLayout computeIpodLayout(const GfxRenderer& renderer) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  IpodLayout l{};
  l.bodyX = 16;
  l.bodyY = IpodMetrics::values.homeTopPadding + 2;
  l.bodyW = screenW - 32;
  l.bodyH = screenH - l.bodyY - IpodMetrics::values.buttonHintsHeight - 8;

  l.lcdX = l.bodyX + 14;
  l.lcdY = l.bodyY + 12;
  l.lcdW = l.bodyW - 28;
  l.lcdH = std::min(IpodMetrics::values.homeCoverTileHeight - 16, l.bodyH - 252);

  // Sleek 35% Left Menu / 65% Right Live Content LCD split so full sub-screens fit comfortably on the right!
  l.splitX = l.lcdX + 146;
  l.headerH = 28;
  l.menuX = l.lcdX + 3;
  l.menuY = l.lcdY + l.headerH + 4;
  l.menuW = (l.splitX - l.lcdX) - 5;
  l.menuH = l.lcdH - l.headerH - 8;

  l.artX = l.splitX + 2;
  l.artY = l.lcdY + 3;
  l.artW = (l.lcdX + l.lcdW - 3) - l.artX;
  l.artH = l.lcdH - 6;
  return l;
}

const char* ipodBookFormat(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) return "EPUB";
  if (FsHelpers::hasXtcExtension(path)) return "XTC";
  if (FsHelpers::hasMarkdownExtension(path)) return "MD";
  if (FsHelpers::hasTxtExtension(path)) return "TXT";
  return "BOOK";
}

void drawClassicWheel(const GfxRenderer& renderer, int cx, int cy, int rOuter, int rInner) {
  // Fast integer ring scanline fill + crisp borders (zero software float cos/sin on ESP32-C3!)
  const int rOutSq = rOuter * rOuter;
  const int rInSq = rInner * rInner;
  const int rOutInnerSq = (rOuter - 2) * (rOuter - 2);
  const int rInOuterSq = (rInner + 2) * (rInner + 2);
  for (int dy = -rOuter; dy <= rOuter; ++dy) {
    const int dy2 = dy * dy;
    const int remOut = rOutSq - dy2;
    if (remOut < 0) continue;
    const int xOut = static_cast<int>(std::sqrt(static_cast<float>(remOut)));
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

  const int midR = (rOuter + rInner) / 2;

  // Top: MENU
  const char* topLbl = "MENU";
  const int topW = renderer.getTextWidth(UI_10_FONT_ID, topLbl, EpdFontFamily::BOLD);
  const int topH = renderer.getLineHeight(UI_10_FONT_ID);
  renderer.drawText(UI_10_FONT_ID, cx - topW / 2, cy - midR - topH / 2, topLbl, true, EpdFontFamily::BOLD);

  // Left: |<< (exact Classic iPod skip-back glyph)
  const int lx = cx - midR;
  renderer.fillRect(lx - 13, cy - 6, 3, 13, true);
  const int l1x[3] = {lx - 10, lx - 1, lx - 1};
  const int l1y[3] = {cy, cy - 6, cy + 6};
  renderer.fillPolygon(l1x, l1y, 3, true);
  const int l2x[3] = {lx, lx + 9, lx + 9};
  const int l2y[3] = {cy, cy - 6, cy + 6};
  renderer.fillPolygon(l2x, l2y, 3, true);

  // Right: >>| (exact Classic iPod skip-forward glyph)
  const int rx = cx + midR;
  const int r1x[3] = {rx - 9, rx - 9, rx};
  const int r1y[3] = {cy - 6, cy + 6, cy};
  renderer.fillPolygon(r1x, r1y, 3, true);
  const int r2x[3] = {rx + 1, rx + 1, rx + 10};
  const int r2y[3] = {cy - 6, cy + 6, cy};
  renderer.fillPolygon(r2x, r2y, 3, true);
  renderer.fillRect(rx + 10, cy - 6, 3, 13, true);

  // Bottom: ▶ || (exact Classic iPod play/pause glyph)
  const int by = cy + midR;
  const int ptx[3] = {cx - 11, cx - 11, cx - 1};
  const int pty[3] = {by - 6, by + 6, by};
  renderer.fillPolygon(ptx, pty, 3, true);
  renderer.fillRect(cx + 3, by - 6, 3, 13, true);
  renderer.fillRect(cx + 9, by - 6, 3, 13, true);
}

void drawIpodChromeAndLcdFrame(const GfxRenderer& renderer, const IpodLayout& l) {
  // Outer sleek Classic iPod body frame
  renderer.drawRoundedRect(l.bodyX, l.bodyY, l.bodyW, l.bodyH, 2, 26, true);
  renderer.drawRoundedRect(l.bodyX + 3, l.bodyY + 3, l.bodyW - 6, l.bodyH - 6, 1, 23, true);

  // Classic iPod LCD black bezel + crisp white screen
  renderer.fillRoundedRect(l.lcdX - 3, l.lcdY - 3, l.lcdW + 6, l.lcdH + 6, 10, Color::Black);
  renderer.fillRoundedRect(l.lcdX, l.lcdY, l.lcdW, l.lcdH, 7, Color::White);

  // Left LCD mini status header: "iPod" + play triangle + mini battery icon
  renderer.fillRectDither(l.lcdX + 2, l.lcdY + 2, (l.splitX - l.lcdX) - 3, l.headerH - 2, Color::LightGray);
  renderer.drawLine(l.lcdX + 1, l.lcdY + l.headerH, l.splitX, l.lcdY + l.headerH, 1, true);
  const int hdrTextY = l.lcdY + (l.headerH - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
  renderer.drawText(SMALL_FONT_ID, l.lcdX + 8, hdrTextY, "iPod", true, EpdFontFamily::BOLD);

  const int battX = l.splitX - 26;
  const int battY = l.lcdY + 8;
  renderer.drawRect(battX, battY, 18, 10, true);
  renderer.fillRect(battX + 18, battY + 3, 2, 4, true);
  const int pctBatt = std::clamp<int>(powerManager.getBatteryPercentage(), 0, 100);
  const int battFill = (14 * pctBatt) / 100;
  if (battFill > 0) renderer.fillRect(battX + 2, battY + 2, battFill, 6, true);
  const int triX = battX - 12;
  const int triCy = l.lcdY + l.headerH / 2;
  const int tx[3] = {triX, triX, triX + 7};
  const int ty[3] = {triCy - 4, triCy + 4, triCy};
  renderer.fillPolygon(tx, ty, 3, true);

  // Vertical split line between Left Menu & Right Live LCD Pane
  renderer.drawLine(l.splitX, l.lcdY + 2, l.splitX, l.lcdY + l.lcdH - 2, 2, true);
}

void drawIpodClickWheel(const GfxRenderer& renderer, const IpodLayout& l) {
  const Rect wheel = IpodTheme::clickWheelRect(renderer);
  const int cx = wheel.x + wheel.width / 2;
  const int cy = wheel.y + wheel.height / 2;
  const int rOuter = wheel.width / 2;
  const int rInner = rOuter * 36 / 100;
  if (rOuter >= 52) {
    drawClassicWheel(renderer, cx, cy, rOuter, rInner);
  }
}

void drawRightPaneHeader(const GfxRenderer& renderer, const IpodLayout& l, const char* leftTitle,
                         const char* rightBadge = nullptr) {
  const int rightHdrH = 26;
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.fillRectDither(l.artX + 1, l.artY, l.artW - 2, rightHdrH, Color::LightGray);
  renderer.drawLine(l.artX, l.artY + rightHdrH, l.artX + l.artW, l.artY + rightHdrH, 1, true);
  int maxLeftW = l.artW - 16;
  if (rightBadge && rightBadge[0] != '\0') {
    const int bw = renderer.getTextWidth(SMALL_FONT_ID, rightBadge, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, l.artX + l.artW - bw - 8, l.artY + (rightHdrH - smallLH) / 2, rightBadge, true,
                      EpdFontFamily::BOLD);
    maxLeftW -= (bw + 10);
  }
  if (leftTitle && leftTitle[0] != '\0') {
    const std::string vis = renderer.truncatedText(SMALL_FONT_ID, leftTitle, std::max(24, maxLeftW),
                                                   EpdFontFamily::BOLD);
    const int pad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, vis.c_str());
    renderer.drawText(SMALL_FONT_ID, l.artX + 8, l.artY + std::max(2, (rightHdrH - smallLH) / 2) + (pad > 0 ? 1 : 0),
                      vis.c_str(), true, EpdFontFamily::BOLD);
  }
}

void drawRightPaneMenuPreview(const GfxRenderer& renderer, const IpodLayout& l, UIIcon icon,
                              const GlobalReadingStats* globalStats) {
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int bodyX = l.artX + 10;
  const int bodyW = l.artW - 20;
  int y = l.artY + 36;
  const int maxY = l.artY + l.artH - 26;

  auto drawRow = [&](const char* left, const char* right, bool bold = false) {
    const int lh = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, left);
    const int pad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, left);
    if (y + pad + lh > maxY) return false;
    const auto style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    int lwMax = bodyW;
    if (right && right[0] != '\0') {
      const int rw = renderer.getTextWidth(SMALL_FONT_ID, right, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, bodyX + bodyW - rw, y + pad, right, true, EpdFontFamily::BOLD);
      lwMax -= (rw + 8);
    }
    const std::string vis = renderer.truncatedText(SMALL_FONT_ID, left, std::max(24, lwMax), style);
    renderer.drawText(SMALL_FONT_ID, bodyX, y + pad, vis.c_str(), true, style);
    y += pad + lh + 7;
    renderer.drawLine(bodyX, y - 3, bodyX + bodyW, y - 3, true);
    return true;
  };

  if (icon == UIIcon::Folder) {
    drawRightPaneHeader(renderer, l, "SD CARD", "FILES");
    auto dir = Storage.open("/");
    int shown = 0;
    if (dir && dir.isDirectory()) {
      char name[96];
      for (auto f = dir.openNextFile(); f && shown < 9; f = dir.openNextFile()) {
        const bool isDir = f.isDirectory();
        f.getName(name, sizeof(name));
        f.close();
        if (name[0] == '\0' || name[0] == '.') continue;
        const std::string_view nameSv(name);
        if (!isDir && !FsHelpers::hasEpubExtension(nameSv) && !FsHelpers::hasXtcExtension(nameSv) &&
            !FsHelpers::hasTxtExtension(nameSv) && !FsHelpers::hasMarkdownExtension(nameSv) &&
            !FsHelpers::hasBmpExtension(nameSv) && !FsHelpers::hasPngExtension(nameSv)) {
          continue;
        }
        if (!drawRow(name, isDir ? ">" : ipodBookFormat(name), isDir)) break;
        ++shown;
      }
      dir.close();
    }
    if (shown == 0) {
      renderer.drawText(UI_10_FONT_ID, bodyX, y + 12, "Press Select to browse", true);
    }
  } else if (icon == UIIcon::Library) {
    drawRightPaneHeader(renderer, l, "PUBLIC LIBRARY", "OPDS");
    const auto& servers = OPDS_STORE.getServers();
    if (servers.empty()) {
      drawRow("Unglue.it Popular", "FREE", true);
      drawRow("Aozora Bunko (JP)", "FREE", true);
      drawRow("Ebooks Gratuits", "FREE", true);
    } else {
      for (size_t i = 0; i < servers.size() && i < 8; ++i) {
        const char* nm = servers[i].name.empty() ? servers[i].url.c_str() : servers[i].name.c_str();
        if (!drawRow(nm, ">", true)) break;
      }
    }
  } else if (icon == UIIcon::Chart) {
    drawRightPaneHeader(renderer, l, "READING STATS", "LIVE");
    char b1[32], b2[32], b3[32], b4[32];
    const uint32_t secs = globalStats ? globalStats->totalReadingSeconds : 0;
    if (secs >= 3600) {
      snprintf(b1, sizeof(b1), "%uh %um", static_cast<unsigned>(secs / 3600),
               static_cast<unsigned>((secs % 3600) / 60));
    } else {
      snprintf(b1, sizeof(b1), "%u min", static_cast<unsigned>(secs / 60));
    }
    snprintf(b2, sizeof(b2), "%u", globalStats ? static_cast<unsigned>(globalStats->totalPagesTurned) : 0u);
    snprintf(b3, sizeof(b3), "%u days",
             globalStats ? static_cast<unsigned>(globalStats->displayLongestReadingStreak()) : 0u);
    snprintf(b4, sizeof(b4), "%u", globalStats ? static_cast<unsigned>(globalStats->completedBooks) : 0u);
    drawRow("Total Time", b1, true);
    drawRow("Pages Turned", b2, true);
    drawRow("Reading Streak", b3, true);
    drawRow("Books Finished", b4, true);
  } else if (icon == UIIcon::BookmarkIcon) {
    drawRightPaneHeader(renderer, l, "BOOKMARKS", "SAVED");
    drawRow("Saved Bookmarks", ">", true);
    drawRow("Saved Clippings", ">", true);
    y += 10;
    renderer.drawText(SMALL_FONT_ID, bodyX, y, "Press Select to open", true, EpdFontFamily::ITALIC);
  } else if (icon == UIIcon::Transfer) {
    drawRightPaneHeader(renderer, l, "FILE TRANSFER", "SYNC");
    const int cx = l.artX + l.artW / 2;
    const int cy = l.artY + 128;
    const char* syncTxt = "SYNC";
    const int sw = renderer.getTextWidth(UI_12_FONT_ID, syncTxt, EpdFontFamily::BOLD);
    const int sh = renderer.getLineHeight(UI_12_FONT_ID);
    const int boxW = std::max(88, sw + 28);
    const int boxH = 48;
    renderer.drawRoundedRect(cx - boxW / 2, cy - boxH / 2, boxW, boxH, 2, 10, true);
    renderer.drawText(UI_12_FONT_ID, cx - sw / 2, cy - sh / 2, syncTxt, true, EpdFontFamily::BOLD);
    const char* t1 = "Wi-Fi & Calibre";
    const int w1 = renderer.getTextWidth(UI_10_FONT_ID, t1, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, cx - w1 / 2, cy + 40, t1, true, EpdFontFamily::BOLD);
    const char* t2 = "Send EPUB, TXT, BMP";
    const int w2 = renderer.getTextWidth(SMALL_FONT_ID, t2);
    renderer.drawText(SMALL_FONT_ID, cx - w2 / 2, cy + 40 + ui10LH + 8, t2, true);
  } else if (icon == UIIcon::Recent || icon == UIIcon::Book) {
    drawRightPaneHeader(renderer, l, "RECENT BOOKS", "LIST");
    const auto& rBooks = RECENT_BOOKS.getBooks();
    int shown = 0;
    for (size_t i = 0; i < rBooks.size() && shown < 9; ++i) {
      if (RecentBooksStore::isMissing(rBooks[i])) continue;
      if (!drawRow(rBooks[i].title.c_str(), ipodBookFormat(rBooks[i].path), i == 0)) break;
      ++shown;
    }
    if (shown == 0) {
      renderer.drawText(SMALL_FONT_ID, bodyX, y + 12, "No recent books yet", true);
    }
  } else {
    // Settings preview
    drawRightPaneHeader(renderer, l, "SETTINGS", "iPod OS");
    drawRow("Display & Themes", ">", true);
    drawRow("Reader & Fonts", ">", true);
    drawRow("Controls & Buttons", ">", true);
    drawRow("System & Power Off", ">", true);
  }

}
}  // namespace

bool IpodTheme::isIpodThemeActive() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::IPOD;
}

void IpodTheme::setHomeSelectedMenu(UIIcon icon, const char* label) {
  gHomeSelectedIcon = icon;
  if (label) {
    strncpy(gHomeSelectedLabel, label, sizeof(gHomeSelectedLabel) - 1);
    gHomeSelectedLabel[sizeof(gHomeSelectedLabel) - 1] = '\0';
  } else {
    gHomeSelectedLabel[0] = '\0';
  }
}

void IpodTheme::setHomeBookFocus(const bool focused) { gHomeBookFocused = focused; }

Rect IpodTheme::deviceBodyRect(const GfxRenderer& renderer) {
  const IpodLayout l = computeIpodLayout(renderer);
  return Rect{l.bodyX, l.bodyY, l.bodyW, l.bodyH};
}

Rect IpodTheme::lcdRect(const GfxRenderer& renderer) {
  const IpodLayout l = computeIpodLayout(renderer);
  return Rect{l.lcdX, l.lcdY, l.lcdW, l.lcdH};
}

Rect IpodTheme::clickWheelRect(const GfxRenderer& renderer) {
  const IpodLayout l = computeIpodLayout(renderer);
  const int wheelAreaTop = l.lcdY + l.lcdH + 10;
  const int wheelAreaBot = l.bodyY + l.bodyH - 10;
  const int wheelAreaH = std::max(80, wheelAreaBot - wheelAreaTop);
  const int cx = l.bodyX + l.bodyW / 2;
  const int cy = wheelAreaTop + wheelAreaH / 2;
  const int rOuter = std::max(0, std::min({120, (wheelAreaH / 2) - 4, (l.bodyW / 2) - 40}));
  return Rect{cx - rOuter, cy - rOuter, rOuter * 2, rOuter * 2};
}

Rect IpodTheme::rightPaneContentRect(const GfxRenderer& renderer) {
  const IpodLayout l = computeIpodLayout(renderer);
  const int rightHdrH = 26;
  return Rect{l.artX + 2, l.artY + rightHdrH + 2, l.artW - 4, l.artH - rightHdrH - 4};
}

void IpodTheme::drawSubscreenShell(const GfxRenderer& renderer, UIIcon activeLeftIcon, const char* rightTitle,
                                   const char* rightBadge) {
  // Top status bar clock + owner name via active theme instance
  GUI.drawTopStatusBarClock(renderer, 0, nullptr, false, 0);
  const int rowY = UITheme::getTopStatusBarInset(renderer);
  GUI.drawTopStatusOwnerName(renderer, rowY, renderer.getScreenWidth() - IpodMetrics::values.headerSidePadding, false);

  const IpodLayout l = computeIpodLayout(renderer);
  drawIpodChromeAndLcdFrame(renderer, l);

  // Pixel-identical Left LCD Main Menu synced with HomeActivity (ZERO jump/reform on Right enter!)
  const int rowCount = std::max(1, gHomeMenuCount);
  const int rowGap = 2;
  const int maxRowsH = l.menuH - 4;
  const int rowH = std::clamp((maxRowsH - rowGap * (rowCount - 1)) / rowCount, 28, 38);
  const int rowStep = rowH + rowGap;
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);

  for (int i = 0; i < rowCount; ++i) {
    const int y = l.menuY + 2 + i * rowStep;
    const bool isSel = (gHomeMenuIcons[i] == activeLeftIcon);
    if (isSel) {
      renderer.fillRectDither(l.menuX + 1, y, l.menuW - 2, rowH, Color::LightGray);
      renderer.drawRect(l.menuX + 1, y, l.menuW - 2, rowH, true);
    }
    const auto style = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const char* lbl = ipodMenuLabelForIcon(gHomeMenuIcons[i]);
    const std::string vis = renderer.truncatedText(UI_10_FONT_ID, lbl, std::max(24, l.menuW - 22), style);
    renderer.drawText(UI_10_FONT_ID, l.menuX + 8, y + (rowH - lineH) / 2, vis.c_str(), true, style);
    if (isSel) {
      renderer.drawText(UI_10_FONT_ID, l.menuX + l.menuW - 14, y + (rowH - lineH) / 2, ">", true,
                        EpdFontFamily::BOLD);
    }
  }

  // Right LCD header bar for the active sub-screen
  drawRightPaneHeader(renderer, l, rightTitle ? rightTitle : "iPod", rightBadge);

  // Click Wheel below the LCD
  drawIpodClickWheel(renderer, l);
}

void IpodTheme::drawCompactListPane(const GfxRenderer& renderer, int itemCount, int selectedIndex, int& topIndex,
                                    int& visibleRowsOut, const std::function<std::string(int)>& leftLabel,
                                    const std::function<std::string(int)>& rightBadge, const char* emptyMsg) {
  const Rect r = rightPaneContentRect(renderer);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.fillRect(r.x, r.y, r.width, r.height, false);

  if (itemCount <= 0) {
    if (emptyMsg && emptyMsg[0] != '\0') {
      const int mw = renderer.getTextWidth(SMALL_FONT_ID, emptyMsg);
      renderer.drawText(SMALL_FONT_ID, r.x + (r.width - mw) / 2, r.y + (r.height - smallLH) / 2, emptyMsg, true);
    }
    visibleRowsOut = 1;
    topIndex = 0;
  } else {
    const int rowH = 30;
    const int padX = 6;
    const int listTop = r.y + 4;
    const int availH = std::max(rowH, r.height - 8);
    const int visRows = std::max(1, availH / rowH);
    visibleRowsOut = visRows;
    const int safeSel = (selectedIndex < 0) ? -1 : std::clamp(selectedIndex, 0, itemCount - 1);
    if (topIndex < 0) topIndex = 0;
    if (safeSel >= 0) {
      if (safeSel < topIndex) topIndex = safeSel;
      if (safeSel >= topIndex + visRows) topIndex = safeSel - visRows + 1;
    }
    topIndex = std::clamp(topIndex, 0, std::max(0, itemCount - visRows));

    const bool hasScroll = itemCount > visRows;
    const int itemW = r.width - padX * 2 - (hasScroll ? 6 : 0);
    const int countToDraw = std::min(visRows, itemCount - topIndex);
    for (int i = 0; i < countToDraw; ++i) {
      const int idx = topIndex + i;
      const int ry = listTop + i * rowH;
      const bool isSel = (idx == safeSel);
      if (isSel) {
        renderer.fillRectDither(r.x + padX - 2, ry, itemW + 4, rowH - 2, Color::LightGray);
        renderer.drawRect(r.x + padX - 2, ry, itemW + 4, rowH - 2, true);
      } else {
        renderer.drawLine(r.x + padX, ry + rowH - 2, r.x + padX + itemW, ry + rowH - 2, true);
      }
      const std::string rightStr = rightBadge ? rightBadge(idx) : std::string();
      const std::string leftStr = leftLabel ? leftLabel(idx) : std::string();
      int maxLeftW = itemW - 8;
      if (!rightStr.empty()) {
        const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightStr.c_str(), EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, r.x + padX + itemW - rw - 4, ry + (rowH - smallLH) / 2, rightStr.c_str(), true,
                          EpdFontFamily::BOLD);
        maxLeftW -= (rw + 10);
      }
      const auto st = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string vis = renderer.truncatedText(SMALL_FONT_ID, leftStr.c_str(), std::max(24, maxLeftW), st);
      const int pad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, vis.c_str());
      renderer.drawText(SMALL_FONT_ID, r.x + padX + 4, ry + std::max(2, (rowH - smallLH) / 2) + (pad > 0 ? 1 : 0),
                        vis.c_str(), true, st);
    }

    if (hasScroll) {
      const int trackX = r.x + r.width - 4;
      const int thumbH = std::max(14, (availH * visRows) / itemCount);
      const int thumbY = listTop + ((availH - thumbH) * topIndex) / std::max(1, itemCount - visRows);
      renderer.fillRect(trackX, thumbY, 3, thumbH, true);
    }
  }

}

void IpodTheme::drawBookNowPlayingPane(const GfxRenderer& renderer, const RecentBook& book,
                                       const BookReadingStats* stats, float progressPercent,
                                       const GlobalReadingStats* globalStats, const char* headerLeft) {
  const IpodLayout l = computeIpodLayout(renderer);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int rightHdrH = 26;

  renderer.fillRect(l.artX + 1, l.artY + rightHdrH + 1, l.artW - 2, l.artH - rightHdrH - 2, false);
  drawRightPaneHeader(renderer, l, headerLeft ? headerLeft : "NOW READING", ipodBookFormat(book.path));

  const int infoReserveH = 140;
  const int coverTopY = l.artY + rightHdrH + 6;
  const int availW = l.artW - 16;
  const int availH = std::max(106, l.artH - rightHdrH - infoReserveH - 12);
  bool drewCover = false;
  const std::string thumbPath = BaseTheme::resolveBookCoverBmpPath(book, 0, IpodMetrics::values.homeCoverHeight);
  if (!thumbPath.empty()) {
    FsFile file;
    if (Storage.openFileForRead("HOME", thumbPath, file)) {
      Bitmap bitmap(file, true);
      if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
        drewCover =
            BaseTheme::drawCenteredCoverBitmap(renderer, bitmap, l.artX + 8, coverTopY, availW, availH, true, 0, false);
      }
      file.close();
    }
  }
  if (!drewCover) {
    const int phW = std::min(144, availW - 10);
    const int phH = std::min(188, availH - 6);
    const int phX = l.artX + (l.artW - phW) / 2;
    const int phY = coverTopY + (availH - phH) / 2;
    BaseTheme::drawBookCoverJacketFallback(renderer, book, phX, phY, phW, phH, progressPercent, 4);
  }

  const int textX = l.artX + 10;
  const int textW = l.artW - 20;
  const float pct = progressPercent >= 0.0f ? std::clamp(progressPercent, 0.0f, 100.0f) : 0.0f;
  const int statsY = l.artY + l.artH - smallLH - 6;
  const int scrubY = statsY - 16;
  const int sepY = l.artY + l.artH - infoReserveH + 2;
  renderer.drawLine(textX, sepY, textX + textW, sepY, true);

  const int titleFont = BaseTheme::bookTitleFontFor(UI_10_FONT_ID, book.title.c_str());
  const int titlePad = BaseTheme::cjkTopPad(renderer, titleFont, book.title.c_str());
  const int effTitleLH = BaseTheme::effectiveTextLineHeight(renderer, titleFont, book.title.c_str());
  int iy = sepY + 6 + titlePad;
  const auto tLines = renderer.wrappedText(titleFont, book.title.c_str(), textW, 2, EpdFontFamily::BOLD);
  for (const auto& line : tLines) {
    if (iy + effTitleLH > scrubY - 6) break;
    const int lw = renderer.getTextWidth(titleFont, line.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(titleFont, textX + (textW - lw) / 2, iy, line.c_str(), true, EpdFontFamily::BOLD);
    iy += effTitleLH + 3;
  }

  const int authPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, book.author.c_str());
  const int effAuthLH = BaseTheme::effectiveTextLineHeight(renderer, SMALL_FONT_ID, book.author.c_str());
  if (!book.author.empty() && iy + authPad + effAuthLH <= scrubY - 6) {
    const auto aVis = renderer.truncatedText(SMALL_FONT_ID, book.author.c_str(), textW, EpdFontFamily::ITALIC);
    const int aw = renderer.getTextWidth(SMALL_FONT_ID, aVis.c_str(), EpdFontFamily::ITALIC);
    renderer.drawText(SMALL_FONT_ID, textX + (textW - aw) / 2, iy + authPad, aVis.c_str(), true, EpdFontFamily::ITALIC);
  }

  const int scrubW = textW;
  renderer.drawRoundedRect(textX, scrubY, scrubW, 9, 1, 4, true);
  const int fillW = static_cast<int>((pct / 100.0f) * static_cast<float>(scrubW - 4));
  if (fillW > 0) {
    renderer.fillRect(textX + 2, scrubY + 2, fillW, 5, true);
  }
  const int knobX = textX + 2 + std::clamp(fillW, 3, scrubW - 5);
  const int kx[4] = {knobX, knobX + 4, knobX, knobX - 4};
  const int ky[4] = {scrubY, scrubY + 4, scrubY + 8, scrubY + 4};
  renderer.fillPolygon(kx, ky, 4, true);

  char metaBuf[44];
  if (stats != nullptr && (stats->totalReadingSeconds >= 60 || stats->totalPagesTurned > 0)) {
    if (stats->totalReadingSeconds >= 3600) {
      snprintf(metaBuf, sizeof(metaBuf), "%.0f%% · %uh%um · %up", pct,
               static_cast<unsigned>(stats->totalReadingSeconds / 3600),
               static_cast<unsigned>((stats->totalReadingSeconds % 3600) / 60),
               static_cast<unsigned>(stats->totalPagesTurned));
    } else {
      snprintf(metaBuf, sizeof(metaBuf), "%.0f%% · %um · %up", pct,
               static_cast<unsigned>(stats->totalReadingSeconds / 60), static_cast<unsigned>(stats->totalPagesTurned));
    }
  } else if (globalStats != nullptr && globalStats->totalPagesTurned > 0) {
    snprintf(metaBuf, sizeof(metaBuf), "%.0f%% · -%.0f%% left", pct, std::max(0.0f, 100.0f - pct));
  } else {
    snprintf(metaBuf, sizeof(metaBuf), "%.0f%% · Ready", pct);
  }
  const auto mVis = renderer.truncatedText(SMALL_FONT_ID, metaBuf, textW, EpdFontFamily::BOLD);
  const int mw = renderer.getTextWidth(SMALL_FONT_ID, mVis.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, textX + (textW - mw) / 2, statsY, mVis.c_str(), true, EpdFontFamily::BOLD);

}

void IpodTheme::drawOptionPopup(const GfxRenderer& renderer, const char* title, const std::vector<std::string>& options,
                                int selectedIndex, bool showConfirmationFooter, const char* cancelLabel,
                                const char* saveLabel, bool saveFocused, int primaryOptionIndex, const char* noteLabel,
                                const char* noteBody, const std::vector<bool>& disabledOptions,
                                int firstOptionIndex) const {
  (void)showConfirmationFooter;
  (void)cancelLabel;
  (void)saveLabel;
  (void)saveFocused;
  (void)primaryOptionIndex;
  (void)noteLabel;
  (void)noteBody;
  // Render OptionPopup cleanly INSIDE the iPod Right LCD Pane (never pops outside the iPod screen!)
  const Rect r = rightPaneContentRect(renderer);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.fillRect(r.x, r.y, r.width, r.height, false);

  const int titleH = smallLH + 10;
  renderer.fillRectDither(r.x, r.y, r.width, titleH, Color::LightGray);
  renderer.drawLine(r.x, r.y + titleH, r.x + r.width, r.y + titleH, true);
  if (title && title[0] != '\0') {
    const std::string tVis = renderer.truncatedText(SMALL_FONT_ID, title, r.width - 12, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, r.x + 6, r.y + (titleH - smallLH) / 2, tVis.c_str(), true, EpdFontFamily::BOLD);
  }

  const int optionCount = static_cast<int>(options.size());
  if (optionCount <= 0) return;

  const int pad = 4;
  const int rowH = smallLH + 10;
  const int rowGap = 2;
  const int listTop = r.y + titleH + pad;
  const int maxListH = std::max(rowH, (r.y + r.height - pad) - listTop);
  const int visibleCount = std::max(1, std::min(optionCount, (maxListH + rowGap) / (rowH + rowGap)));
  const int safeSel = std::clamp(selectedIndex, 0, optionCount - 1);
  const int startIdx = firstOptionIndex >= 0
                           ? std::clamp(firstOptionIndex, 0, std::max(0, optionCount - visibleCount))
                           : std::clamp(safeSel - visibleCount / 2, 0, std::max(0, optionCount - visibleCount));
  const bool hasScroll = visibleCount < optionCount;
  const int itemW = r.width - pad * 2 - (hasScroll ? 6 : 0);

  for (int i = 0; i < visibleCount; ++i) {
    const int idx = startIdx + i;
    const int ry = listTop + i * (rowH + rowGap);
    const bool isSel = (idx == safeSel);
    const bool disabled = idx < static_cast<int>(disabledOptions.size()) && disabledOptions[idx];
    if (isSel) {
      renderer.fillRectDither(r.x + pad, ry, itemW, rowH, Color::LightGray);
      renderer.drawRect(r.x + pad, ry, itemW, rowH, true);
    }
    const auto style = isSel ? EpdFontFamily::BOLD : (disabled ? EpdFontFamily::ITALIC : EpdFontFamily::REGULAR);
    const std::string vis = renderer.truncatedText(SMALL_FONT_ID, options[idx].c_str(), std::max(20, itemW - 14), style);
    const int tPad = BaseTheme::cjkTopPad(renderer, SMALL_FONT_ID, vis.c_str());
    renderer.drawText(SMALL_FONT_ID, r.x + pad + 6, ry + std::max(2, (rowH - smallLH) / 2) + (tPad > 0 ? 1 : 0),
                      vis.c_str(), true, style);
  }

  if (hasScroll) {
    const int trackX = r.x + r.width - 4;
    const int trackH = maxListH;
    const int thumbH = std::max(14, (trackH * visibleCount) / optionCount);
    const int thumbY = listTop + ((trackH - thumbH) * startIdx) / std::max(1, optionCount - visibleCount);
    renderer.fillRect(trackX, thumbY, 3, thumbH, true);
  }
}

void IpodTheme::drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                           const bool readerContext) const {
  if (title == nullptr && !readerContext) {
    drawTopStatusBarClock(renderer, rect.y, nullptr, false, 0);
    const int rowY = rect.y + UITheme::getTopStatusBarInset(renderer);
    drawTopStatusOwnerName(renderer, rowY, rect.x + rect.width - IpodMetrics::values.headerSidePadding, false);
    return;
  }
  LyraTheme::drawHeader(renderer, rect, title, subtitle, readerContext);
}

void IpodTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                    int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                    bool& bufferRestored, const std::function<bool()>& storeCoverBuffer,
                                    const BookReadingStats* stats, float progressPercent,
                                    const GlobalReadingStats* globalStats, const char* currentChapterTitle) const {
  (void)currentChapterTitle;

  const IpodLayout l = computeIpodLayout(renderer);
  const int bookCount = std::min(static_cast<int>(recentBooks.size()), IpodMetrics::values.homeRecentBooksCount);
  const bool inDeck = (bookCount > 0 && selectorIndex >= 0 && selectorIndex < bookCount);
  const int activeIdx = inDeck ? selectorIndex : (lastCardIndex >= 0 && lastCardIndex < bookCount ? lastCardIndex : 0);

  // Always render the live shrunk Right LCD Pane preview matching the currently highlighted Left Menu item!
  // (No separate book-deck mode on Home — Side Up/Down controls Left Pane, Front Right enters Right Pane!)
  const int rightPaneMode =
      gHomeBookFocused ? 0x100 + activeIdx : static_cast<int>(gHomeSelectedIcon);
  if (rightPaneMode != lastRightPaneMode) {
    lastRightPaneMode = rightPaneMode;
    coverRendered = false;
    coverBufferStored = false;
    bufferRestored = false;
  }

  if (!bufferRestored || !coverRendered) {
    renderer.fillRect(rect.x, rect.y, rect.width, rect.height, false);
    drawIpodChromeAndLcdFrame(renderer, l);
    if (gHomeBookFocused && inDeck) {
      drawBookNowPlayingPane(renderer, recentBooks[activeIdx], stats, progressPercent, globalStats, "NOW READING");
    } else {
      drawRightPaneMenuPreview(renderer, l, gHomeSelectedIcon, globalStats);
    }
  }
}

void IpodTheme::drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                               const std::function<const char*(int index)>& buttonLabel,
                               const std::function<UIIcon(int index)>& rowIcon) const {
  (void)rect;
  const IpodLayout l = computeIpodLayout(renderer);

  // Sync exact Left Menu icon list so drawSubscreenShell() is 100% pixel-identical (zero reforming on Right enter!)
  if (rowIcon != nullptr && buttonCount > 0) {
    gHomeMenuCount = std::min(buttonCount, kMaxIpodMenuItems);
    for (int i = 0; i < gHomeMenuCount; ++i) {
      gHomeMenuIcons[i] = rowIcon(i);
    }
  }

  // Outer sleek Classic iPod body frame (wraps top LCD + bottom Click Wheel as ONE unified iPod!)
  renderer.drawRoundedRect(l.bodyX, l.bodyY, l.bodyW, l.bodyH, 2, 26, true);
  renderer.drawRoundedRect(l.bodyX + 3, l.bodyY + 3, l.bodyW - 6, l.bodyH - 6, 1, 23, true);

  // 1) Draw Vertical Classic iPod Menu directly inside the LEFT pane of the top LCD screen!
  renderer.fillRect(l.menuX, l.menuY, l.menuW, l.menuH, false);
  if (buttonCount > 0) {
    const int rowGap = 2;
    const int maxRowsH = l.menuH - 4;
    const int rowH = std::clamp((maxRowsH - rowGap * std::max(0, buttonCount - 1)) / std::max(1, buttonCount), 28, 38);
    const int rowStep = rowH + rowGap;
    const int lineH = renderer.getLineHeight(UI_10_FONT_ID);

    for (int i = 0; i < buttonCount; ++i) {
      const int y = l.menuY + 2 + i * rowStep;
      if (y + rowH > l.menuY + l.menuH) break;
      const bool isSel = (i == selectedIndex);
      TouchRegistry::getInstance().add(Rect{l.menuX, y, l.menuW, rowH}, i, TouchRegistry::Item);

      if (isSel) {
        renderer.fillRectDither(l.menuX + 1, y, l.menuW - 2, rowH, Color::LightGray);
        renderer.drawRect(l.menuX + 1, y, l.menuW - 2, rowH, true);
      }

      const char* label = rowIcon != nullptr ? ipodMenuLabelForIcon(rowIcon(i))
                                             : (buttonLabel != nullptr ? buttonLabel(i) : "");
      if (!label) label = "";
      const auto style = isSel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string vis = renderer.truncatedText(UI_10_FONT_ID, label, std::max(24, l.menuW - 22), style);
      renderer.drawText(UI_10_FONT_ID, l.menuX + 8, y + (rowH - lineH) / 2, vis.c_str(), true, style);
      if (isSel) {
        renderer.drawText(UI_10_FONT_ID, l.menuX + l.menuW - 14, y + (rowH - lineH) / 2, ">", true,
                          EpdFontFamily::BOLD);
      }
    }

  }

  // 2) Draw Big Symmetrical Centered Classic Click Wheel in the bottom half of the iPod body!
  drawIpodClickWheel(renderer, l);
}
