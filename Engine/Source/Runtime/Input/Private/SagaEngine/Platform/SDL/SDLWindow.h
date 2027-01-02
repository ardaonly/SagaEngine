// SPDX-License-Identifier: MPL-2.0
/// @file SDLWindow.h
/// @brief SDL2 implementation of IWindow; manages a single SDL_Window and its event pump.

#pragma once

#include "SagaEngine/Platform/IWindow.h"
#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <functional>

namespace Saga {

// ─── SDL Window Implementation ────────────────────────────────────────────────

/// Concrete IWindow backed by an SDL2 SDL_Window.
///
/// Responsibility boundary:
///   - Owns the SDL_Window* handle and its lifetime.
///   - Holds its own SDL video and event subsystem references.
///   - Does NOT own the RHI swap chain; the RHI borrows GetNativeHandle()
///     to create its own surface/swap chain on top of this window.
///
/// Threading: all methods must be called from the main thread.
class SDLWindow final : public IWindow
{
public:
    SDLWindow()  = default;
    ~SDLWindow() override;

    // ─── IWindow Interface ────────────────────────────────────────────────────

    /// Initialize SDL, create the OS window, and set up platform-specific hints.
    /// Returns false if SDL_InitSubSystem or SDL_CreateWindow fails; logs the error detail.
    bool Init(const WindowDesc& desc) override;

    /// Process all pending SDL events; sets ShouldClose() on SDL_QUIT or ESC.
    void PollEvents() override;

    /// Present the rendered frame.
    /// When no RHI swap chain is connected, this updates the window and
    /// maintains the frame timing. Once RHI is connected, it delegates to RHI.
    void Present() override;

    /// Destroy this SDL_Window and release its subsystem references.
    void Shutdown() override;

    // ─── State Queries ────────────────────────────────────────────────────────

    [[nodiscard]] bool     ShouldClose()       const noexcept override { return m_ShouldClose; }
    [[nodiscard]] void*    GetNativeHandle()   const noexcept override { return m_Window;      }
    [[nodiscard]] void*    GetOSNativeHandle() const noexcept override;
    [[nodiscard]] uint32_t GetWidth()          const noexcept override { return m_Width;       }
    [[nodiscard]] uint32_t GetHeight()         const noexcept override { return m_Height;      }

    // ─── Extended Features ────────────────────────────────────────────────────

    /// Set the window title at runtime.
    void SetTitle(const std::string& title) override;
    [[nodiscard]] bool ConfirmMicrophone() override;
    void SetMicrophoneActive(bool active) override;
    [[nodiscard]] bool ConfirmWebcam() override;
    void SetWebcamActive(bool active) override;

    /// Set the window size at runtime.
    [[nodiscard]] bool SetSize(uint32_t width, uint32_t height) override;

    /// Set whether the window should be fullscreen.
    void SetFullscreen(bool fullscreen) override;

    /// Set whether VSync is enabled.
    void SetVSync(bool vsync);

    /// Set the window's minimum size (0,0 = no limit).
    void SetMinimumSize(uint32_t width, uint32_t height);

    // ─── Multi-Monitor Support ────────────────────────────────────────────────

    /// Get the number of connected displays.
    [[nodiscard]] int GetDisplayCount() const noexcept;

    /// Get the name of a display by index.
    /// @param displayIndex  0-based display index.
    /// @return Display name string, or empty string on error.
    [[nodiscard]] std::string GetDisplayName(int displayIndex = 0) const noexcept;

    /// Get the display bounds (in global coordinates) for a display.
    /// @param displayIndex  0-based display index.
    /// @param outX          Output: display origin X.
    /// @param outY          Output: display origin Y.
    /// @param outWidth      Output: display width.
    /// @param outHeight     Output: display height.
    /// @return true on success; false if display index is invalid.
    [[nodiscard]] bool GetDisplayBounds(int displayIndex, int* outX, int* outY,
                                         int* outWidth, int* outHeight) const noexcept;

    /// Move the window to a specific display (centered on that display).
    /// @param displayIndex  0-based display index.
    void MoveToDisplay(int displayIndex) noexcept;

    /// Get the current display index the window is on.
    [[nodiscard]] int GetCurrentDisplayIndex() const noexcept;

    // ─── Window Icon ──────────────────────────────────────────────────────────

    /// Set the window icon from a file path (PNG, BMP, or ICO).
    /// @param iconPath  Path to the icon file.
    /// @return true on success; false if file not found or invalid format.
    bool SetIconFromFile(const char* iconPath) noexcept;

    /// Set the window icon from raw RGBA data.
    /// @param data   Raw pixel data (RGBA, 4 bytes per pixel).
    /// @param width  Icon width in pixels.
    /// @param height Icon height in pixels.
    void SetIconFromMemory(const uint8_t* data, int width, int height) noexcept;

    // ─── Borderless Mode ─────────────────────────────────────────────────────

    /// Set whether the window is borderless (no title bar, no window decorations).
    /// @param borderless  true for borderless; false for normal windowed.
    void SetBorderless(bool borderless) noexcept override;
    bool GetPosition(int& x, int& y) const noexcept override;
    void SetPosition(int x, int y) noexcept override;
    bool SetOpacity(float value) noexcept override;
    float Opacity() const noexcept override;
    bool HasFocus() const noexcept override;

    /// Query whether the window is currently borderless.
    [[nodiscard]] bool IsBorderless() const noexcept override;

    // ─── High-DPI Support ─────────────────────────────────────────────────────

    [[nodiscard]] WindowMetrics GetMetrics() const noexcept override;

private:
    // ─── Internal Helpers ─────────────────────────────────────────────────────

    void RefreshSize();

    /// Handle a single SDL_Event; returns true if the event caused a state change.
    bool DispatchEvent(const SDL_Event& event) noexcept;

    // ─── Member Data ──────────────────────────────────────────────────────────

    SDL_Window*   m_Window      = nullptr; ///< Owned SDL window handle.
#ifdef _WIN32
    void*         m_LargeIcon   = nullptr;
    void*         m_SmallIcon   = nullptr;
#endif
    void*         m_GLContext   = nullptr; ///< Optional SDL_GLContext for OpenGL fallback.
    uint32_t      m_Width       = 0;       ///< Current client width in pixels.
    uint32_t      m_Height      = 0;       ///< Current client height in pixels.
    bool          m_ShouldClose = false;   ///< Set true when quit has been requested.
    bool          m_SDLOwned    = false;   ///< True if this instance holds SDL subsystem references.
    bool          m_VSync       = true;    ///< VSync enabled state.
    bool          m_Fullscreen  = false;   ///< Fullscreen state.
    bool          m_HighDPI     = false;   ///< High-DPI aware window.
#if defined(SDL_VIDEO_DRIVER_COCOA)
    mutable SDL_MetalView m_MetalView = nullptr;
#endif
    mutable NativeWindowHandle m_NativeHandle{}; ///< Cached OS handle payload.
    std::string   m_Title;                 ///< Current window title.
    bool          m_MicrophoneActive = false;
    bool          m_WebcamActive = false;
};

} // namespace Saga
