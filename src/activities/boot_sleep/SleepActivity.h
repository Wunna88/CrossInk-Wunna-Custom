#pragma once
#include <string>
#include <utility>

#include "activities/Activity.h"

class Bitmap;

class SleepActivity final : public Activity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool canSnapshotOverlayBackground,
                         std::string currentBookPath = {}, bool fromTimeout = false,
                         GfxRenderer::Orientation sleepPopupOrientation = GfxRenderer::Orientation::Portrait)
      : Activity("Sleep", renderer, mappedInput),
        canSnapshotOverlayBackground(canSnapshotOverlayBackground),
        currentBookPath(std::move(currentBookPath)),
        fromTimeout(fromTimeout),
        sleepPopupOrientation(sleepPopupOrientation) {}
  void onEnter() override;

 private:
  void renderDefaultSleepScreen() const;
  void renderCustomSleepScreen() const;
  void renderCoverSleepScreen() const;
  void renderCalendarSleepScreen() const;
  void renderQrSleepScreen() const;
  void renderThemeMatchSleepScreen() const;
  void renderThemeMirrorSleepScreen() const;
  void renderTypographyQuoteSleepScreen() const;
  void renderIpodPlayerSleepScreen() const;
  void renderRetroStageSleepScreen() const;
  void renderPokeballSleepScreen() const;
  void renderTcgCardSleepScreen() const;
  void renderDinoSleepScreen() const;
  void renderBookshelfSleepScreen() const;
  void renderPhotoAlbumSleepScreen() const;
#ifndef CROSSINK_DISABLE_SPECIAL_SLEEP
  void renderSpecialSleepScreen() const;
  void renderSpideySleepScreen() const;
  void renderCharacterPolaroidSleepScreen(bool isSpidey) const;
#endif
  bool renderBitmapSleepScreen(Bitmap& bitmap) const;
  void renderLastScreenSleepScreen() const;
  void renderBlankSleepScreen() const;
  void renderOverlaySleepScreen() const;
  bool canSnapshotOverlayBackground = false;
  bool overlayBackgroundBufferStored = false;
  std::string currentBookPath;
  bool fromTimeout = false;
  GfxRenderer::Orientation sleepPopupOrientation = GfxRenderer::Orientation::Portrait;
};
