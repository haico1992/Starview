#pragma once

#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _WIN32
#include <d2d1_2.h>
#endif
#include <string>
#include <vector>
#include <chrono>
#include <memory>
#include "Starview.h"
#include "PaneTypes.h"
#include "EditState.h"

// --- Global App Context ---
class AppContext {
public:
    static AppContext& GetInstance();

    bool IsFullScreen = false;
    bool WindowSizeRestoredFromConfig = false;
    WINDOWPLACEMENT SavedWindowPlacement = { sizeof(WINDOWPLACEMENT), 0, 0, {0,0}, {0,0}, {0,0,0,0} };

    bool ProgrammaticResize = false;
    bool DeferProgrammaticZoomResizeSync = false;

    bool IsLoading = false;
    bool IsImageScaled = false;
    bool AnimPlaying = true;
    int AnimInspectorFrame = -1;

private:
    AppContext() = default;
    ~AppContext() = default;

    AppContext(const AppContext&) = delete;
    AppContext& operator=(const AppContext&) = delete;
};

class UIRenderer;
class CImageLoader;
extern std::unique_ptr<UIRenderer> g_uiRenderer;
extern std::unique_ptr<CImageLoader> g_imageLoader;
extern float g_uiScale;

namespace Starview { enum class PaintLayer : uint32_t; }
void RequestRepaint(Starview::PaintLayer layer);

#define g_isFullScreen AppContext::GetInstance().IsFullScreen
#define g_isLoading AppContext::GetInstance().IsLoading
