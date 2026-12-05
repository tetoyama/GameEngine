// =======================================================================
//
// PlayerApplication.h
//
// Portable Player の起動・Main Loop・終了。OS / Graphics API には
// platform::IPlatform と RHI 越しにだけ触る。
//
// 起動例:
//   GameEnginePlayer --pack StarterScene.gepak
//   GameEnginePlayer --project Templates/StarterScene --engine-root .
//   GameEnginePlayer --pack X.gepak --hidden --backend vulkan \
//       --player-view-realtime 1280x720 --capture-frame 60 --capture-path out.png
//
// =======================================================================
#pragma once

namespace player {

int RunPlayer(int argc, char** argv);

} // namespace player
