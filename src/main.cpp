#include <Geode/Geode.hpp>
#include <Geode/modify/CCEGLView.hpp>
#include <Geode/modify/GameManager.hpp>
#include <Geode/modify/GraphicsReloadLayer.hpp>
#include <Geode/modify/VideoOptionsLayer.hpp>

#include "bindings/GLFW.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <tuple>

using namespace geode::prelude;


enum class DisplayMode { Windowed, Borderless, BorderlessFix, Exclusive };

std::array<DisplayMode, 3> kFullscreenTypes {
    DisplayMode::BorderlessFix, DisplayMode::Borderless, DisplayMode::Exclusive
};
std::array<char const*, 3> kFullscreenTypeNames { "Windowed", "Borderless", "Exclusive" };
int kExclusiveType = 2;

struct WindowedPlacement {
    POINT clientOrigin{};
    SIZE clientSize{};
    CCSize resolution;
    bool maximized = false;
    bool valid = false;
};

struct WindowedRects {
    RECT client;
    RECT outer;
};

WindowedPlacement g_windowed;
bool g_inPerformReload = false;
bool g_qualityChanged = false;
bool g_inGdModeSwitch = false;

DisplayMode modeFromFlags(bool fullscreen, bool borderless, bool fix) {
    if (!fullscreen) return DisplayMode::Windowed;
    if (!borderless) return DisplayMode::Exclusive;
    return fix ? DisplayMode::BorderlessFix : DisplayMode::Borderless;
}

DisplayMode currentMode(CCEGLView* view) {
    return modeFromFlags(view->m_bIsFullscreen, view->m_bIsBorderless, view->m_bIsFix);
}

DisplayMode preferredFullscreenType() {
    auto gm = GameManager::get();
    return modeFromFlags(true, gm->getGameVariable("0170"), gm->getGameVariable("0175"));
}

MONITORINFO monitorInfo(HWND hwnd) {
    MONITORINFO info{ sizeof(info) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
    return info;
}

bool glfwWindowLooksValid(GLFWwindow* window) {
    if (!window) return false;
    for (int value : {
        glfw::Window::resizable(window), glfw::Window::decorated(window),
        glfw::Window::autoIconify(window), glfw::Window::floating(window)
    }) {
        if (value != 0 && value != 1) return false;
    }
    return glfw::Window::handle(window) && !glfw::Window::monitor(window);
}

LONG_PTR glfwWindowStyle(bool decorated, bool resizable, LONG_PTR current) {
    LONG_PTR style = WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX;
    if (!decorated) style |= WS_POPUP;
    else {
        style |= WS_CAPTION;
        if (resizable) style |= WS_MAXIMIZEBOX | WS_THICKFRAME;
    }
    return style | (current & (WS_VISIBLE | WS_MINIMIZE));
}

bool runningUnderWine() {
    static bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}

void setGlfwWindowShape(GLFWwindow* window, int width, int height, int frameWidth, int frameHeight) {
    glfw::Window::numer(window) = width;
    glfw::Window::denom(window) = height;
    glfw::Window::frameWidth(window) = frameWidth;
    glfw::Window::frameHeight(window) = frameHeight;
}

void presetFrameSize(CCEGLView* view, int width, int height) {
    float scale = static_cast<float>(view->m_nRetinaFactor) * view->m_fFrameZoomFactor;
    if (scale <= 0.f) scale = 1.f;
    view->CCEGLViewProtocol::setFrameSize(width / scale, height / scale);
}

void saveDisplayState(bool fullscreen, bool borderless, bool fix) {
    auto view = CCEGLView::get();
    view->m_bIsFullscreen = fullscreen;
    view->m_bIsBorderless = borderless;
    view->m_bIsFix = fix;

    auto app = CCApplication::sharedApplication();
    app->setFullscreen(fullscreen);
    app->setBorderless(borderless);

    auto gm = GameManager::get();
    Hook* megaHackHook = nullptr;
    if (PlayLayer::get() || LevelEditorLayer::get()) {
        if (auto megaHack = Loader::get()->getLoadedMod("absolllute.megahack")) {
            for (auto hook : megaHack->getHooks()) {
                if (hook->getDisplayName() == "GameManager::setGameVariable" && hook->isEnabled()) {
                    megaHackHook = hook;
                    (void)hook->disable();
                    break;
                }
            }
        }
    }
    gm->setGameVariable("0025", !fullscreen);
    if (megaHackHook) (void)megaHackHook->enable();
    gm->setGameVariable("0170", borderless);
    gm->setGameVariable("0175", fix);
}

WindowedRects windowedRects(CCEGLView* view, HWND hwnd, DWORD style, DWORD exStyle) {
    auto resolution = view->getWindowedSize();
    bool resolutionChanged = resolution.width != g_windowed.resolution.width
        || resolution.height != g_windowed.resolution.height;
    int width;
    int height;
    if (g_windowed.valid && !resolutionChanged) {
        width = g_windowed.clientSize.cx;
        height = g_windowed.clientSize.cy;
    }
    else if (resolution.width > 0 && resolution.height > 0) {
        width = static_cast<int>(resolution.width);
        height = static_cast<int>(resolution.height);
    }
    else {
        width = g_windowed.valid ? g_windowed.clientSize.cx : 1280;
        height = g_windowed.valid ? g_windowed.clientSize.cy : 720;
    }

    RECT frame{ 0, 0, 0, 0 };
    AdjustWindowRectEx(&frame, style, FALSE, exStyle);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;

    auto info = monitorInfo(hwnd);
    RECT const& mon = info.rcMonitor;
    RECT const& work = info.rcWork;

    float maxWidth = static_cast<float>((mon.right - mon.left) - frameWidth);
    float maxHeight = static_cast<float>((mon.bottom - mon.top) - frameHeight);
    if (width > maxWidth || height > maxHeight) {
        float scale = (std::min)(maxWidth / width, maxHeight / height);
        width = static_cast<int>(width * scale);
        height = static_cast<int>(height * scale);
    }

    LONG outerWidth = width + frameWidth;
    LONG outerHeight = height + frameHeight;
    LONG left;
    LONG top;
    if (g_windowed.valid) {
        left = g_windowed.clientOrigin.x + frame.left;
        top = g_windowed.clientOrigin.y + frame.top;
        left = (std::max)((std::min)(left, work.right - outerWidth), work.left);
        top = (std::max)((std::min)(top, work.bottom - outerHeight), work.top);
    }
    else {
        left = mon.left + ((mon.right - mon.left) - outerWidth) / 2;
        top = mon.top + ((mon.bottom - mon.top) - outerHeight) / 2;
    }

    RECT outer{ left, top, left + outerWidth, top + outerHeight };
    RECT client{ left - frame.left, top - frame.top, left - frame.left + width, top - frame.top + height };
    return { client, outer };
}

void enterBorderless(CCEGLView* view, HWND hwnd, GLFWwindow* window, bool fix) {
    RECT mon = monitorInfo(hwnd).rcMonitor;
    int width = mon.right - mon.left + (fix ? 1 : 0);
    int height = mon.bottom - mon.top + (fix ? 1 : 0);

    presetFrameSize(view, width, height);
    glfw::Window::decorated(window) = 0;
    setGlfwWindowShape(window, width, height, 0, 0);

    bool resizable = glfw::Window::resizable(window) != 0;
    SetWindowLongPtrW(hwnd, GWL_STYLE, glfwWindowStyle(false, resizable, GetWindowLongPtrW(hwnd, GWL_STYLE)));
    SetWindowPos(
        hwnd, fix ? HWND_TOPMOST : HWND_NOTOPMOST,
        mon.left, mon.top, width, height,
        SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW
    );
    view->updateWindow(width, height);

    saveDisplayState(true, true, fix);
}

void leaveBorderless(CCEGLView* view, HWND hwnd, GLFWwindow* window) {
    bool resizable = glfw::Window::resizable(window) != 0;
    LONG_PTR style = glfwWindowStyle(true, resizable, GetWindowLongPtrW(hwnd, GWL_STYLE));
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    auto [client, outer] = windowedRects(view, hwnd, static_cast<DWORD>(style), static_cast<DWORD>(exStyle));
    int width = client.right - client.left;
    int height = client.bottom - client.top;

    presetFrameSize(view, width, height);
    glfw::Window::decorated(window) = 1;
    setGlfwWindowShape(
        window, width, height,
        (outer.right - outer.left) - width, (outer.bottom - outer.top) - height
    );

    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowPos(
        hwnd, HWND_NOTOPMOST,
        outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top,
        SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW
    );

    RECT actualOuter{};
    RECT actualClient{};
    if (GetWindowRect(hwnd, &actualOuter) && GetClientRect(hwnd, &actualClient)) {
        setGlfwWindowShape(
            window, width, height,
            (actualOuter.right - actualOuter.left) - actualClient.right,
            (actualOuter.bottom - actualOuter.top) - actualClient.bottom
        );
    }

    if (g_windowed.maximized) {
        ShowWindow(hwnd, SW_MAXIMIZE);
        RECT maximized{};
        GetClientRect(hwnd, &maximized);
        width = maximized.right - maximized.left;
        height = maximized.bottom - maximized.top;
    }

    view->updateWindow(width, height);
    if (runningUnderWine()) ClipCursor(nullptr);
    if (!g_windowed.valid && !g_windowed.maximized) view->centerWindow();

    saveDisplayState(false, view->m_bIsBorderless, view->m_bIsFix);
}

int g_coverAttempts = 0;

void coverMonitorIfShrunk() {
    auto view = CCEGLView::get();
    if (!view) return;
    DisplayMode mode = currentMode(view);
    if (mode != DisplayMode::Borderless && mode != DisplayMode::BorderlessFix) return;
    GLFWwindow* window = view->m_pMainWindow;
    if (!glfwWindowLooksValid(window)) return;
    HWND hwnd = glfw::Window::handle(window);
    if (IsIconic(hwnd)) return;

    bool fix = mode == DisplayMode::BorderlessFix;
    RECT mon = monitorInfo(hwnd).rcMonitor;
    RECT rect{};
    GetWindowRect(hwnd, &rect);
    bool covers = rect.left <= mon.left && rect.top <= mon.top
        && rect.right >= mon.right - 1 && rect.bottom >= mon.bottom;
    if (covers) {
        g_coverAttempts = 0;
        return;
    }
    if (g_coverAttempts >= 3) return;
    g_coverAttempts++;
    enterBorderless(view, hwnd, window, fix);
}

WNDPROC g_glfwWindowProc = nullptr;

LRESULT CALLBACK sizeSyncWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int width = LOWORD(lParam);
    int height = HIWORD(lParam);
    auto view = CCEGLView::get();
    if (msg == WM_SIZE && wParam != SIZE_MINIMIZED && width > 0 && height > 0 && view) {
        GLFWwindow* window = view->m_pMainWindow;
        if (window && !glfw::Window::monitor(window)) {
            glfw::Window::numer(window) = width;
            glfw::Window::denom(window) = height;
            queueInMainThread([] { coverMonitorIfShrunk(); });
        }
    }
    return CallWindowProcW(g_glfwWindowProc, hwnd, msg, wParam, lParam);
}

void installSizeSync() {
    auto view = CCEGLView::get();
    if (!runningUnderWine() || !view || !glfwWindowLooksValid(view->m_pMainWindow)) return;
    HWND hwnd = glfw::Window::handle(view->m_pMainWindow);
    auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    if (current == sizeSyncWindowProc) return;
    g_glfwWindowProc = current;
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(sizeSyncWindowProc));
    coverMonitorIfShrunk();
}

bool applyDisplayMode(DisplayMode target) {
    auto view = CCEGLView::get();
    if (!view) return false;

    DisplayMode current = currentMode(view);
    if (current == target) return true;
    if (current == DisplayMode::Exclusive || target == DisplayMode::Exclusive) return false;

    GLFWwindow* window = view->m_pMainWindow;
    if (!glfwWindowLooksValid(window)) {
        log::error("GLFW window layout doesn't match the expected offsets, not switching in place");
        return false;
    }
    HWND hwnd = glfw::Window::handle(window);

    if (target == DisplayMode::Windowed) {
        leaveBorderless(view, hwnd, window);
    }
    else {
        if (current == DisplayMode::Windowed) {
            g_windowed.resolution = view->getWindowedSize();
            g_windowed.maximized = IsZoomed(hwnd) != 0;
            if (g_windowed.maximized) ShowWindow(hwnd, SW_RESTORE);

            RECT client{};
            POINT origin{ 0, 0 };
            if (GetClientRect(hwnd, &client) && ClientToScreen(hwnd, &origin)) {
                g_windowed.clientOrigin = origin;
                g_windowed.clientSize = { client.right - client.left, client.bottom - client.top };
                g_windowed.valid = g_windowed.clientSize.cx > 0 && g_windowed.clientSize.cy > 0;
            }
        }
        enterBorderless(view, hwnd, window, target == DisplayMode::BorderlessFix);
    }
    return true;
}

DisplayMode requestedMode(bool fullscreen, bool borderless, bool fix) {
    if (g_inPerformReload) return modeFromFlags(fullscreen, borderless, fix);
    return fullscreen ? preferredFullscreenType() : DisplayMode::Windowed;
}

void toggleFullscreen() {
    auto view = CCEGLView::get();
    if (!view) return;

    auto scene = CCDirector::get()->getRunningScene();
    if (scene && scene->getChildByType<VideoOptionsLayer>(0)) {
        Notification::create("Close Video Options to Quick Switch", NotificationIcon::Warning)->show();
        return;
    }

    DisplayMode target = view->m_bIsFullscreen ? DisplayMode::Windowed : preferredFullscreenType();
    if (currentMode(view) == DisplayMode::Exclusive || target == DisplayMode::Exclusive) {
        Notification::create("Switch off Exclusive in Video Options to Quick Switch", NotificationIcon::Warning)->show();
        return;
    }
    if (!applyDisplayMode(target)) {
        Notification::create("Unknown Error! Try Restarting Your Game!", NotificationIcon::Error)->show();
    }
}

class $modify(FTGraphicsReloadLayer, GraphicsReloadLayer) {
    void performReload() {
        g_inPerformReload = true;
        g_qualityChanged = m_quality != CCDirector::get()->getLoadedTextureQuality();
        GraphicsReloadLayer::performReload();
        g_inPerformReload = false;
    }
};

class $modify(FTGameManager, GameManager) {
    void reloadAll(bool switchingModes, bool toFullscreen, bool borderless, bool fix, bool unused) {
        if (!switchingModes) return GameManager::reloadAll(switchingModes, toFullscreen, borderless, fix, unused);

        DisplayMode target = requestedMode(toFullscreen, borderless, fix);
        if (!applyDisplayMode(target)) {
            if (toFullscreen) {
                borderless = target != DisplayMode::Exclusive;
                fix = target == DisplayMode::BorderlessFix;
            }
            g_inGdModeSwitch = true;
            GameManager::reloadAll(switchingModes, toFullscreen, borderless, fix, unused);
            g_inGdModeSwitch = false;
            return;
        }
        if (g_inPerformReload && !g_qualityChanged) {
            this->queueReloadMenu(true);
            return;
        }
        GameManager::reloadAll(false, toFullscreen, borderless, fix, unused);
    }
};

class $modify(FTEGLView, CCEGLView) {
    void toggleFullScreen(bool fullscreen, bool borderless, bool fix) {
        if (!g_inGdModeSwitch) {
            DisplayMode target = requestedMode(fullscreen, borderless, fix);
            if (applyDisplayMode(target)) return;
            if (fullscreen) {
                borderless = target != DisplayMode::Exclusive;
                fix = target == DisplayMode::BorderlessFix;
            }
        }
        CCEGLView::toggleFullScreen(fullscreen, borderless, fix);
        installSizeSync();

        auto gm = GameManager::get();
        gm->setGameVariable("0025", !m_bIsFullscreen);
        if (m_bIsFullscreen) {
            gm->setGameVariable("0170", m_bIsBorderless);
            gm->setGameVariable("0175", m_bIsFix);
        }
    }
};

class $modify(FTVideoOptionsLayer, VideoOptionsLayer) {
    struct Fields {
        CCLabelBMFont* typeLabel = nullptr;
        CCLabelBMFont* exclusiveHint = nullptr;
    };

    bool init() {
        if (!VideoOptionsLayer::init()) return false;

        if (!m_borderlessToggle || !m_fixToggle || !m_borderlessLabel || !m_fixLabel) {
            log::error("couldn't find togglers!");
            return true;
        }
        for (CCNode* node : { static_cast<CCNode*>(m_borderlessToggle), static_cast<CCNode*>(m_fixToggle),
                              static_cast<CCNode*>(m_borderlessLabel), static_cast<CCNode*>(m_fixLabel) }) {
            node->setVisible(false);
        }

        float rowMenuY = m_borderlessToggle->getPositionY();
        float rowLayerY = m_mainLayer->convertToNodeSpace(m_buttonMenu->convertToWorldSpace({ 0.f, rowMenuY })).y;
        float centerX = m_selectedResolutionLabel->getPositionX();

        auto typeLabel = CCLabelBMFont::create("Borderless", "bigFont.fnt");
        typeLabel->setScale(m_selectedResolutionLabel->getScale());
        typeLabel->setPosition({ centerX, rowLayerY });
        m_mainLayer->addChild(typeLabel);
        m_fields->typeLabel = typeLabel;

        for (auto [frame, step, x] : {
            std::tuple{ "edit_leftBtn_001.png", -1, m_prevResolutionBtn->getPositionX() },
            std::tuple{ "edit_rightBtn_001.png", 1, m_nextResolutionBtn->getPositionX() },
        }) {
            auto arrow = CCMenuItemSpriteExtra::create(
                CCSprite::createWithSpriteFrameName(frame), this,
                menu_selector(FTVideoOptionsLayer::onFullscreenTypeArrow)
            );
            arrow->setTag(step);
            arrow->setSizeMult(2.f);
            arrow->setPosition({ x, rowMenuY });
            m_buttonMenu->addChild(arrow);
        }

        auto hint = CCLabelBMFont::create("Switch off Exclusive in Video Options to Quick Switch", "bigFont.fnt");
        hint->limitLabelWidth(240.f, 0.35f, 0.1f);
        hint->setColor({ 255, 200, 100 });
        hint->setPosition({ centerX, (rowLayerY + m_windowedResolutionLabel->getPositionY()) / 2.f });
        m_mainLayer->addChild(hint);
        m_fields->exclusiveHint = hint;

        this->updateFullscreenTypeLabel();
        return true;
    }

    int selectedType() {
        if (!m_borderless) return kExclusiveType;
        return m_fix ? 0 : 1;
    }

    void updateFullscreenTypeLabel() {
        int type = this->selectedType();
        if (auto label = m_fields->typeLabel) {
            label->setString(kFullscreenTypeNames[type]);
            label->setColor(m_fullscreen ? ccColor3B{ 255, 255, 255 } : ccColor3B{ 150, 150, 150 });
        }
        if (auto hint = m_fields->exclusiveHint) hint->setVisible(type == kExclusiveType);
    }

    void onFullscreenTypeArrow(CCObject* sender) {
        int type = (this->selectedType() + static_cast<CCNode*>(sender)->getTag() + 3) % 3;
        m_borderless = kFullscreenTypes[type] != DisplayMode::Exclusive;
        m_fix = kFullscreenTypes[type] == DisplayMode::BorderlessFix;
        this->updateFullscreenTypeLabel();
    }

    void onFullscreen(CCObject* sender) {
        VideoOptionsLayer::onFullscreen(sender);
        this->updateFullscreenTypeLabel();
    }

    void saveFullscreenType() {
        auto gm = GameManager::get();
        gm->setGameVariable("0170", m_borderless);
        gm->setGameVariable("0175", m_fix);
        auto view = CCEGLView::get();
        view->m_bIsBorderless = m_borderless;
        view->m_bIsFix = m_fix;
    }

    void onApply(CCObject* sender) {
        auto gm = GameManager::get();
        auto view = CCEGLView::get();

        auto key = static_cast<CCString*>(m_availableResolutions->objectAtIndex(m_currentResolution));
        bool otherChanges = key->intValue() != gm->m_resolution || m_textureQuality != gm->m_texQuality;
        bool typeChanged = gm->getGameVariable("0170") != m_borderless || gm->getGameVariable("0175") != m_fix;

        if (otherChanges) {
            if (!m_fullscreen) this->saveFullscreenType();
            return VideoOptionsLayer::onApply(sender);
        }

        DisplayMode target = modeFromFlags(m_fullscreen, m_borderless, m_fix);
        DisplayMode current = currentMode(view);
        if (target != current) {
            bool exclusive = target == DisplayMode::Exclusive || current == DisplayMode::Exclusive;
            if (exclusive || !applyDisplayMode(target)) return VideoOptionsLayer::onApply(sender);
            if (!m_fullscreen) this->saveFullscreenType();
            return;
        }

        if (!m_fullscreen && typeChanged) {
            this->saveFullscreenType();
            Notification::create(
                fmt::format("Fullscreen type set to {}", kFullscreenTypeNames[this->selectedType()]),
                NotificationIcon::Success
            )->show();
            return;
        }

        VideoOptionsLayer::onApply(sender);
    }
};

$on_mod(Loaded) {
    listenForKeybindSettingPresses("toggle-key", [](Keybind const&, bool down, bool repeat, double) {
        if (down && !repeat) geode::queueInMainThread([] { toggleFullscreen(); });
    });
    geode::queueInMainThread([] { installSizeSync(); });
}

