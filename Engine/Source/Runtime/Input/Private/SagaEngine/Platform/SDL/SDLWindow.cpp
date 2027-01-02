// SPDX-License-Identifier: MPL-2.0
/// @file SDLWindow.cpp
/// @brief SDL2 implementation of IWindow; manages window lifecycle and event dispatch.
///
/// Features:
///   - Multi-monitor support: display enumeration, window placement
///   - Window icon: PNG/BMP/ICO loading via SDL_image or raw SDL surface
///   - Borderless mode: SDL_WINDOW_BORDERLESS for kiosk/overlay use cases
///   - High-DPI: SDL_WINDOW_ALLOW_HIGHDPI with drawable size queries

#include "SagaEngine/Platform/SDL/SDLWindow.h"
#include "SagaEngine/Core/Log/Log.h"
#ifdef _WIN32
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#endif
#include <SDL2/SDL.h>
#if defined(__linux__) && defined(SDL_VIDEO_DRIVER_X11)
#   if defined(__has_include)
#       if !__has_include(<X11/Xlib.h>)
#           undef SDL_VIDEO_DRIVER_X11
#       endif
#   endif
#endif
#include <SDL2/SDL_syswm.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include <algorithm>
#include <climits>
#include <cstring>

// SDL_image is optional; fall back to SDL's built-in BMP loader if unavailable.
#ifdef SAGA_USE_SDL_IMAGE
    #include <SDL2/SDL_image.h>
#endif

namespace Saga {

namespace
{

#if defined(__linux__)
struct SDLX11WindowInfoFallback
{
    void*     display  = nullptr;
    uintptr_t windowId = 0;
};

SDLX11WindowInfoFallback ReadX11WindowInfo(const SDL_SysWMinfo& wmInfo) noexcept
{
#   if defined(SDL_VIDEO_DRIVER_X11)
    return {
        wmInfo.info.x11.display,
        static_cast<uintptr_t>(wmInfo.info.x11.window),
    };
#   else
    // Some distro/package builds expose the X11 runtime backend but do not put
    // Xlib headers on the compile include path. SDL still writes the X11 pair
    // into the union area: Display* followed by Window/XID.
    struct RawX11Info
    {
        void*     display;
        uintptr_t window;
    };
    const auto* raw = reinterpret_cast<const RawX11Info*>(&wmInfo.info);
    return {raw->display, raw->window};
#   endif
}
#endif

} // namespace

// ─── Construction & Destruction ───────────────────────────────────────────────

SDLWindow::~SDLWindow()
{
    if (m_Window)
        Shutdown();
}

// ─── Initialization ───────────────────────────────────────────────────────────

bool SDLWindow::Init(const WindowDesc& desc)
{
    m_ShouldClose = false;
    m_VSync = desc.vsync;
    m_Title = desc.title;
    m_HighDPI = desc.highDPI;

    // Set high-DPI hint before SDL_Init.
    if (m_HighDPI)
    {
#if SDL_VERSION_ATLEAST(2, 0, 1)
        SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
        SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
#endif
    }

#if defined(__linux__)
    // The bundled Vulkan backend needs X11. Keep explicit driver choices
    // and limit the hint to opening the first display.
    const auto* display = SDL_getenv("DISPLAY");
    const auto* wayland = SDL_getenv("WAYLAND_DISPLAY");
    const bool hinted = desc.preferX11 && display && *display && wayland && *wayland &&
        !SDL_WasInit(SDL_INIT_VIDEO) && !SDL_GetHint(SDL_HINT_VIDEODRIVER) &&
        SDL_SetHint(SDL_HINT_VIDEODRIVER, "x11");
#endif
    const int initialized = SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
#if defined(__linux__)
    if (hinted) SDL_ResetHint(SDL_HINT_VIDEODRIVER);
#endif
    if (initialized != 0)
    {
        LOG_ERROR("SDLWindow", "SDL_InitSubSystem failed: %s", SDL_GetError());
        return false;
    }

    m_SDLOwned = true;

    Uint32 flags = SDL_WINDOW_SHOWN | (desc.resizable ? SDL_WINDOW_RESIZABLE : 0u);

    if (m_HighDPI)
        flags |= SDL_WINDOW_ALLOW_HIGHDPI;

    if (desc.borderless)
        flags |= SDL_WINDOW_BORDERLESS;

    // Desktop fullscreen keeps the display's mode, so switching apps is quick.
    m_Fullscreen = desc.fullscreen;
    if (m_Fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

#if defined(__linux__)
    const char* videoDriver = SDL_GetCurrentVideoDriver();
    if (videoDriver && std::strcmp(videoDriver, "wayland") == 0)
    {
        flags |= SDL_WINDOW_VULKAN;
    }
    else if (videoDriver && std::strcmp(videoDriver, "x11") == 0)
    {
        flags |= SDL_WINDOW_OPENGL;
    }
#endif

    // Position window on the requested display.
    int windowX = SDL_WINDOWPOS_CENTERED_DISPLAY(desc.displayIndex);
    int windowY = SDL_WINDOWPOS_CENTERED_DISPLAY(desc.displayIndex);

    // A window larger than the screen's free area opens smaller, in the same
    // shape, so its title bar and edges stay on the screen.
    int width = static_cast<int>(desc.width);
    int height = static_cast<int>(desc.height);
    SDL_Rect usable{};
    if (!m_Fullscreen && width > 0 && height > 0 &&
        SDL_GetDisplayUsableBounds(desc.displayIndex, &usable) == 0 && usable.w > 0 && usable.h > 0)
    {
        const double room = (std::min)(0.9 * usable.w / width, 0.9 * usable.h / height);
        if (room < 1.0)
        {
            width = (std::max)(1, static_cast<int>(width * room));
            height = (std::max)(1, static_cast<int>(height * room));
        }
    }

    m_Window = SDL_CreateWindow(
        desc.title.c_str(),
        windowX,
        windowY,
        width,
        height,
        flags
    );

#if defined(__linux__)
    if (!m_Window && (flags & SDL_WINDOW_VULKAN) != 0)
    {
        LOG_WARN("SDLWindow", "SDL_CreateWindow with Vulkan flag failed: %s", SDL_GetError());
        flags &= ~SDL_WINDOW_VULKAN;
        m_Window = SDL_CreateWindow(
            desc.title.c_str(),
            windowX,
            windowY,
            width,
            height,
            flags
        );
    }
#endif

    if (!m_Window)
    {
        LOG_ERROR("SDLWindow", "SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
        m_SDLOwned = false;
        return false;
    }

    // SDL has one event queue per process. One pump dispatches to all game windows.
    SDL_SetWindowData(m_Window, "Saga.SDLWindow", this);
    m_Width  = static_cast<uint32_t>(width);
    m_Height = static_cast<uint32_t>(height);

#ifdef _WIN32
    if (!desc.iconExecutable.empty())
    {
        const auto* native = static_cast<NativeWindowHandle*>(GetOSNativeHandle());
        if (native && native->backend == NativeWindowBackend::Win32 && native->window)
        {
            const auto hwnd = static_cast<HWND>(native->window);
            const auto path = SagaEngine::Core::PathFromUtf8(desc.iconExecutable);
            HICON large = nullptr, small = nullptr;
            ExtractIconExW(path.c_str(), 0, &large, &small, 1);
            m_LargeIcon = large;
            m_SmallIcon = small;
            if (large) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large));
            if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
        }
    }
#endif

#if defined(__linux__)
    if ((flags & SDL_WINDOW_OPENGL) != 0)
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

        m_GLContext = SDL_GL_CreateContext(m_Window);
        if (!m_GLContext)
        {
            LOG_WARN("SDLWindow", "SDL_GL_CreateContext failed: %s", SDL_GetError());
        }
        else if (SDL_GL_MakeCurrent(m_Window, static_cast<SDL_GLContext>(m_GLContext)) != 0)
        {
            LOG_WARN("SDLWindow", "SDL_GL_MakeCurrent failed: %s", SDL_GetError());
            SDL_GL_DeleteContext(static_cast<SDL_GLContext>(m_GLContext));
            m_GLContext = nullptr;
        }
        else
        {
            SDL_GL_SetSwapInterval(desc.vsync ? 1 : 0);
            LOG_INFO("SDLWindow", "OpenGL context created for X11 fallback.");
        }
    }
#endif

    // Log display info for high-DPI setups.
    if (m_HighDPI)
    {
        const auto size = GetMetrics();
        LOG_INFO("SDLWindow", "High-DPI window: client %ux%u, drawable %ux%u, scale %.2f",
                 size.width, size.height, size.pixelWidth, size.pixelHeight, size.ScaleX());
    }

    // Log display count.
    const int displayCount = GetDisplayCount();
    LOG_INFO("SDLWindow", "Window created: title=%s, size=%ux%u, displays=%d, driver=%s",
             desc.title.c_str(), m_Width, m_Height, displayCount,
             SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "unknown");

    return true;
}

// ─── Event Processing ─────────────────────────────────────────────────────────

void SDLWindow::PollEvents()
{
    // Pump the OS event queue, then selectively extract only the events
    // that belong to the window layer.  Keyboard, mouse, and gamepad
    // events stay in the queue so the InputManager (SDLInputBackend) can
    // consume them later in the same frame.
    SDL_PumpEvents();

    SDL_Event events[32];

    // ── SDL_QUIT ─────────────────────────────────────────────────────
    int count = SDL_PeepEvents(events, 32, SDL_GETEVENT, SDL_QUIT, SDL_QUIT);
    for (int i = 0; i < count; ++i)
        DispatchEvent(events[i]);

    // ── SDL_WINDOWEVENT (resize, close, expose, …) ──────────────────
    while ((count = SDL_PeepEvents(events, 32, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT)) > 0)
        for (int i = 0; i < count; ++i)
        {
            auto* target = SDL_GetWindowFromID(events[i].window.windowID);
            if (!target) continue; // Destroyed after the event was queued.
            if (auto* owner = static_cast<SDLWindow*>(SDL_GetWindowData(target, "Saga.SDLWindow")))
                owner->DispatchEvent(events[i]);
        }
}

// ─── Present ──────────────────────────────────────────────────────────────────

void SDLWindow::Present()
{
    // When an RHI swap chain is connected (D3D12, Vulkan, etc.) it owns
    // the back buffer and calls Present() itself in EndFrame().
    // SDL_UpdateWindowSurface conflicts with the RHI's swap chain and
    // causes an immediate crash on D3D12, so skip it entirely.
    if (m_Window && !IsRHIOwnsPresent())
    {
        SDL_UpdateWindowSurface(m_Window);
    }
}

// ─── Extended Features ────────────────────────────────────────────────────────

bool SDLWindow::ConfirmMicrophone()
{
    if (!m_Window) return false;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Don't allow"},
        {0, 1, "Allow this session"}
    };
    const SDL_MessageBoxData prompt{
        SDL_MESSAGEBOX_INFORMATION, m_Window, "Allow microphone access?",
        "This game can react to your voice, keep the last 10 seconds in memory and replay a clip locally.\n"
        "Capture pauses when the game loses focus. Press F8 to revoke access and clear the recording.",
        2, buttons, nullptr};
    int choice = 0;
    return SDL_ShowMessageBox(&prompt, &choice) == 0 && choice == 1;
}

void SDLWindow::SetMicrophoneActive(bool active)
{
    if (!m_Window || active == m_MicrophoneActive) return;
    m_MicrophoneActive = active;
    SetTitle(m_Title);
}

bool SDLWindow::ConfirmWebcam()
{
    if (!m_Window) return false;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Don't allow"},
        {0, 1, "Allow this session"}
    };
    const SDL_MessageBoxData prompt{
        SDL_MESSAGEBOX_INFORMATION, m_Window, "Allow webcam access?",
        "This game can show your live webcam image and measure motion and brightness.\n"
        "The webcam package does not save or send video. Capture pauses when the game loses focus.\n"
        "A green camera means the webcam is active. Press F9 to revoke access for this session.",
        2, buttons, nullptr};
    int choice = 0;
    return SDL_ShowMessageBox(&prompt, &choice) == 0 && choice == 1;
}

void SDLWindow::SetWebcamActive(bool active)
{
    if (!m_Window || active == m_WebcamActive) return;
    m_WebcamActive = active;
    SetTitle(m_Title);
}

void SDLWindow::SetTitle(const std::string& title)
{
    if (m_Window)
    {
        std::string decorated;
        if (m_WebcamActive) decorated += "[Webcam on - F9 to stop] ";
        if (m_MicrophoneActive) decorated += "[Mic on - F8 to stop] ";
        SDL_SetWindowTitle(m_Window, (decorated + title).c_str());
        m_Title = title;
    }
}

bool SDLWindow::SetSize(uint32_t width, uint32_t height)
{
    if (!m_Window || !width || !height || width > INT_MAX || height > INT_MAX)
        return false;

    SDL_SetWindowSize(m_Window, static_cast<int>(width), static_cast<int>(height));
    RefreshSize();
    return m_Width == width && m_Height == height;
}

void SDLWindow::RefreshSize()
{
    // The window manager may clamp a request or queue multiple notifications.
    int width = 0, height = 0;
    SDL_GetWindowSize(m_Window, &width, &height);
    if (width <= 0 || height <= 0) return;
    const auto w = static_cast<uint32_t>(width);
    const auto h = static_cast<uint32_t>(height);
    if (m_Width == w && m_Height == h) return;

    m_Width = w;
    m_Height = h;
    LOG_INFO("SDLWindow", "Resized to %u x %u", w, h);
    if (m_OnResize) m_OnResize(w, h);
}

void SDLWindow::SetFullscreen(bool fullscreen)
{
    if (m_Window && m_Fullscreen != fullscreen)
    {
        m_Fullscreen = fullscreen;
        SDL_SetWindowFullscreen(m_Window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        LOG_INFO("SDLWindow", "Fullscreen %s", fullscreen ? "enabled" : "disabled");
    }
}

void SDLWindow::SetVSync(bool vsync)
{
    m_VSync = vsync;
    // VSync is typically handled by the RHI swap chain; store for future use.
}

void SDLWindow::SetMinimumSize(uint32_t width, uint32_t height)
{
    if (m_Window)
    {
        SDL_SetWindowMinimumSize(m_Window, static_cast<int>(width), static_cast<int>(height));
    }
}

// ─── Multi-Monitor Support ────────────────────────────────────────────────────

int SDLWindow::GetDisplayCount() const noexcept
{
    return SDL_GetNumVideoDisplays();
}

std::string SDLWindow::GetDisplayName(int displayIndex) const noexcept
{
    if (!m_Window || displayIndex < 0 || displayIndex >= SDL_GetNumVideoDisplays())
        return {};

    const char* name = SDL_GetDisplayName(displayIndex);
    return name ? std::string(name) : std::string();
}

bool SDLWindow::GetDisplayBounds(int displayIndex, int* outX, int* outY,
                                  int* outWidth, int* outHeight) const noexcept
{
    if (!m_Window || displayIndex < 0 || displayIndex >= SDL_GetNumVideoDisplays())
        return false;

    SDL_Rect bounds;
    if (SDL_GetDisplayBounds(displayIndex, &bounds) != 0)
    {
        LOG_WARN("SDLWindow", "SDL_GetDisplayBounds failed for display %d: %s",
                 displayIndex, SDL_GetError());
        return false;
    }

    if (outX) *outX = bounds.x;
    if (outY) *outY = bounds.y;
    if (outWidth) *outWidth = bounds.w;
    if (outHeight) *outHeight = bounds.h;
    return true;
}

void SDLWindow::MoveToDisplay(int displayIndex) noexcept
{
    if (!m_Window || displayIndex < 0 || displayIndex >= SDL_GetNumVideoDisplays())
    {
        LOG_WARN("SDLWindow", "Invalid display index %d (max %d)",
                 displayIndex, SDL_GetNumVideoDisplays() - 1);
        return;
    }

    SDL_Rect bounds;
    if (SDL_GetDisplayBounds(displayIndex, &bounds) != 0)
    {
        LOG_WARN("SDLWindow", "Failed to get bounds for display %d", displayIndex);
        return;
    }

    // Center the window on the target display.
    const int x = bounds.x + (bounds.w - static_cast<int>(m_Width)) / 2;
    const int y = bounds.y + (bounds.h - static_cast<int>(m_Height)) / 2;

    SDL_SetWindowPosition(m_Window, x, y);

    LOG_INFO("SDLWindow", "Window moved to display %d at (%d, %d)", displayIndex, x, y);
}

int SDLWindow::GetCurrentDisplayIndex() const noexcept
{
    if (!m_Window)
        return -1;

    return SDL_GetWindowDisplayIndex(m_Window);
}

// ─── Window Icon ──────────────────────────────────────────────────────────────

bool SDLWindow::SetIconFromFile(const char* iconPath) noexcept
{
    if (!m_Window || !iconPath)
        return false;

#ifdef SAGA_USE_SDL_IMAGE
    // Use SDL_image for PNG/ICO support.
    SDL_Surface* iconSurface = IMG_Load(iconPath);
#else
    // Fallback: SDL's built-in BMP loader only.
    SDL_Surface* iconSurface = SDL_LoadBMP(iconPath);
#endif

    if (!iconSurface)
    {
        LOG_ERROR("SDLWindow", "Failed to load icon from '%s': %s",
                  iconPath, SDL_GetError());
        return false;
    }

    SetIconFromMemory(
        reinterpret_cast<const uint8_t*>(iconSurface->pixels),
        iconSurface->w,
        iconSurface->h
    );

    SDL_FreeSurface(iconSurface);
    return true;
}

void SDLWindow::SetIconFromMemory(const uint8_t* data, int width, int height) noexcept
{
    if (!m_Window || !data || width <= 0 || height <= 0)
        return;

    // Create a 32-bit RGBA surface for the icon.
    SDL_Surface* iconSurface = SDL_CreateRGBSurfaceFrom(
        const_cast<uint8_t*>(data),
        width,
        height,
        32,            // bits per pixel
        width * 4,     // pitch (bytes per row)
        0x000000FFu,   // R mask
        0x0000FF00u,   // G mask
        0x00FF0000u,   // B mask
        0xFF000000u    // A mask
    );

    if (!iconSurface)
    {
        LOG_ERROR("SDLWindow", "SDL_CreateRGBSurfaceFrom failed for icon: %s", SDL_GetError());
        return;
    }

    SDL_SetWindowIcon(m_Window, iconSurface);
    SDL_FreeSurface(iconSurface);

    LOG_DEBUG("SDLWindow", "Window icon set: %dx%d pixels", width, height);
}

// ─── Borderless Mode ──────────────────────────────────────────────────────────

void SDLWindow::SetBorderless(bool borderless) noexcept
{
    if (!m_Window || IsBorderless() == borderless)
        return;

    if (borderless)
        SDL_SetWindowBordered(m_Window, SDL_FALSE);
    else
        SDL_SetWindowBordered(m_Window, SDL_TRUE);

    LOG_INFO("SDLWindow", "Borderless %s", borderless ? "enabled" : "disabled");
}

// ─── High-DPI Support ─────────────────────────────────────────────────────────

bool SDLWindow::GetPosition(int& x, int& y) const noexcept
{
    const char* driver = SDL_GetCurrentVideoDriver();
    if (!m_Window || !driver) return false;
    // On Wayland and single-window drivers SDL may only remember a request.
    if (std::strcmp(driver, "x11") && std::strcmp(driver, "windows") &&
        std::strcmp(driver, "cocoa")) return false;
    SDL_GetWindowPosition(m_Window, &x, &y);
    return true;
}

void SDLWindow::SetPosition(int x, int y) noexcept
{
    int oldX, oldY;
    if (GetPosition(oldX, oldY)) SDL_SetWindowPosition(m_Window, x, y);
}

bool SDLWindow::IsBorderless() const noexcept
{
    return m_Window && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_BORDERLESS);
}

bool SDLWindow::SetOpacity(float value) noexcept
{
    return m_Window && value >= 0 && value <= 1 && SDL_SetWindowOpacity(m_Window, value) == 0;
}

float SDLWindow::Opacity() const noexcept
{
    float value = 1;
    return m_Window && SDL_GetWindowOpacity(m_Window, &value) == 0 ? value : 1.0f;
}

bool SDLWindow::HasFocus() const noexcept
{
    return m_Window && SDL_GetKeyboardFocus() == m_Window;
}

WindowMetrics SDLWindow::GetMetrics() const noexcept
{
    if (!m_Window) return {};
    int w = 0, h = 0;
    SDL_GetWindowSize(m_Window, &w, &h);
    if (w <= 0 || h <= 0) return {};
    WindowMetrics result{static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
    if ((SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) == 0)
    {
        // SDL 2.26+ supports non-GL windows, including native swap chains.
        SDL_GetWindowSizeInPixels(m_Window, &w, &h);
        if (w > 0 && h > 0)
        {
            result.pixelWidth = static_cast<uint32_t>(w);
            result.pixelHeight = static_cast<uint32_t>(h);
        }
    }
    return result;
}

// ─── Event Dispatch ───────────────────────────────────────────────────────────

bool SDLWindow::DispatchEvent(const SDL_Event& event) noexcept
{
    switch (event.type)
    {
        case SDL_QUIT:
            LOG_INFO("SDLWindow", "SDL_QUIT received.");
            m_ShouldClose = true;
            return true;

        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_CLOSE)
            {
                LOG_INFO("SDLWindow", "SDL_WINDOWEVENT_CLOSE received.");
                m_ShouldClose = true;
                return true;
            }

            if (event.window.event == SDL_WINDOWEVENT_RESIZED ||
                event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
            {
                RefreshSize();
                return true;
            }

            if (event.window.event == SDL_WINDOWEVENT_EXPOSED)
            {
                // When an RHI swap chain owns presentation, the software surface
                // must not be touched — SDL_UpdateWindowSurface conflicts with
                // the D3D12/Vulkan swap chain and causes a crash.
                if (!IsRHIOwnsPresent())
                    SDL_UpdateWindowSurface(m_Window);
                return true;
            }

            if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
                event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            {
                const bool focused =
                    event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED;
                if (m_OnFocusChanged)
                    m_OnFocusChanged(focused);
                return true;
            }
            break;

        // Keyboard events are NOT processed here — they belong to the
        // InputManager.  SDLWindow::PollEvents uses SDL_PeepEvents so
        // keyboard events stay in the queue for SDLInputBackend.

        default:
            break;
    }

    return false;
}

// ─── Shutdown ─────────────────────────────────────────────────────────────────

void SDLWindow::Shutdown()
{
    if (m_GLContext)
    {
        if (SDL_GL_GetCurrentContext() == m_GLContext)
            SDL_GL_MakeCurrent(nullptr, nullptr);
        SDL_GL_DeleteContext(static_cast<SDL_GLContext>(m_GLContext));
        m_GLContext = nullptr;
        LOG_INFO("SDLWindow", "OpenGL context destroyed.");
    }

    if (m_Window)
    {
#if defined(SDL_VIDEO_DRIVER_COCOA)
        if (m_MetalView) SDL_Metal_DestroyView(m_MetalView);
        m_MetalView = nullptr;
#endif
        SDL_SetWindowData(m_Window, "Saga.SDLWindow", nullptr);
        SDL_DestroyWindow(m_Window);
        m_Window = nullptr;
#ifdef _WIN32
        if (m_LargeIcon) DestroyIcon(static_cast<HICON>(m_LargeIcon));
        if (m_SmallIcon) DestroyIcon(static_cast<HICON>(m_SmallIcon));
        m_LargeIcon = nullptr;
        m_SmallIcon = nullptr;
#endif
        LOG_INFO("SDLWindow", "Window destroyed.");
    }

    if (m_SDLOwned)
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
        m_SDLOwned = false;
        LOG_INFO("SDLWindow", "SDL subsystems released.");
    }

    m_ShouldClose = false;
}

// ─── OS Native Handle ────────────────────────────────────────────────────────

void* SDLWindow::GetOSNativeHandle() const noexcept
{
    if (!m_Window) return nullptr;

    SDL_SysWMinfo wmInfo{};
    SDL_VERSION(&wmInfo.version);
    if (!SDL_GetWindowWMInfo(m_Window, &wmInfo))
    {
        LOG_ERROR("SDLWindow", "SDL_GetWindowWMInfo failed: %s", SDL_GetError());
        return nullptr;
    }

    m_NativeHandle = {};

#if defined(_WIN32)
    m_NativeHandle.backend = NativeWindowBackend::Win32;
    m_NativeHandle.window  = wmInfo.info.win.window;
    return &m_NativeHandle;
#elif defined(__linux__)
    switch (wmInfo.subsystem)
    {
        case SDL_SYSWM_X11:
        {
            const auto x11 = ReadX11WindowInfo(wmInfo);
            m_NativeHandle.backend  = NativeWindowBackend::X11;
            m_NativeHandle.display  = x11.display;
            m_NativeHandle.windowId = x11.windowId;
            m_NativeHandle.window   = reinterpret_cast<void*>(m_NativeHandle.windowId);
            return &m_NativeHandle;
        }
#   if defined(SDL_VIDEO_DRIVER_WAYLAND)
        case SDL_SYSWM_WAYLAND:
            m_NativeHandle.backend = NativeWindowBackend::Wayland;
            m_NativeHandle.display = wmInfo.info.wl.display;
            m_NativeHandle.surface = wmInfo.info.wl.surface;
            m_NativeHandle.window  = wmInfo.info.wl.surface;
            return &m_NativeHandle;
#   endif
        default:
            LOG_ERROR("SDLWindow", "Unsupported SDL window subsystem: %d",
                      static_cast<int>(wmInfo.subsystem));
            return nullptr;
    }
#elif defined(SDL_VIDEO_DRIVER_COCOA)
    // Vulkan via MoltenVK needs the NSView carrying this window's CAMetalLayer.
    if (wmInfo.subsystem != SDL_SYSWM_COCOA) return nullptr;
    if (!m_MetalView) m_MetalView = SDL_Metal_CreateView(m_Window);
    if (!m_MetalView) return nullptr;
    m_NativeHandle.backend = NativeWindowBackend::Cocoa;
    m_NativeHandle.window  = wmInfo.info.cocoa.window;
    m_NativeHandle.surface = m_MetalView;
    return &m_NativeHandle;
#else
    return nullptr;
#endif
}

} // namespace Saga
