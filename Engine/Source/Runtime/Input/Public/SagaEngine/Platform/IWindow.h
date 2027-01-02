// SPDX-License-Identifier: MPL-2.0
/// @file IWindow.h
/// @brief Platform-agnostic window interface for the SagaEngine windowing layer.

#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace Saga {

enum class NativeWindowBackend : uint8_t
{
    Unknown = 0,
    Win32,
    X11,
    Wayland,
    Cocoa,
};

/// Opaque platform-window payload passed to graphics backends.
///
/// The pointer returned by IWindow::GetOSNativeHandle() remains owned by the
/// window object and is valid until Shutdown().
struct NativeWindowHandle
{
    NativeWindowBackend backend       = NativeWindowBackend::Unknown;
    void*               window        = nullptr; ///< HWND / NSWindow* or toolkit window pointer.
    void*               display       = nullptr; ///< Display* / wl_display* where applicable.
    void*               surface       = nullptr; ///< wl_surface* or Metal-backed NSView* where applicable.
    void*               xcbConnection = nullptr; ///< xcb_connection_t* when available.
    uintptr_t           windowId      = 0;       ///< X11 Window/XID when applicable.
};

// ─── Window Configuration ─────────────────────────────────────────────────────

/// Initialization parameters passed to IWindow::Init().
/// All fields carry engine-wide defaults; override per launch target.
struct WindowDesc
{
    std::string title       = "SagaEngine";  ///< Title bar text.
    uint32_t    width       = 1280;          ///< Client area width in pixels.
    uint32_t    height      = 720;           ///< Client area height in pixels.
    bool        vsync       = true;          ///< Synchronize present to monitor refresh.
    bool        resizable   = true;          ///< Allow runtime resize by the OS.
    bool        highDPI     = false;         ///< Enable high-DPI / Retina support.
    bool        borderless  = false;         ///< Create borderless window (no decorations).
    bool        fullscreen  = false;         ///< Fill the display, at its own resolution.
    int         displayIndex = 0;            ///< Initial display index (0 = primary).
    std::string iconExecutable{};            ///< Optional Windows application icon source (UTF-8).
    bool        preferX11 = false;           ///< For renderers that require X11 on Linux, including via XWayland.
};

// ─── Window Interface ─────────────────────────────────────────────────────────

/// One snapshot of pointer coordinates (window units) and render target pixels.
/// A minimized or unavailable surface has no drawable extent.
struct WindowMetrics
{
    uint32_t width = 0, height = 0;
    uint32_t pixelWidth = 0, pixelHeight = 0;

    [[nodiscard]] bool Drawable() const noexcept
    {
        return width && height && pixelWidth && pixelHeight;
    }

    [[nodiscard]] float ScaleX() const noexcept
    {
        return Drawable() ? static_cast<float>(pixelWidth) / width : 1.0f;
    }
    [[nodiscard]] float ScaleY() const noexcept
    {
        return Drawable() ? static_cast<float>(pixelHeight) / height : 1.0f;
    }
};

/// Abstracts a single OS window and its associated event pump.
///
/// Lifecycle contract:
///   Init() → [game loop: PollEvents / Present] → Shutdown()
///
/// Ownership: the window owns its native handle.
/// The RHI swap chain does NOT own the window — it borrows GetNativeHandle().
class IWindow
{
public:
    virtual ~IWindow() = default;

    /// Initialize the native window using the given descriptor.
    /// Returns false on failure; engine must not call any other method in that case.
    virtual bool Init(const WindowDesc& desc) = 0;

    /// Drain the OS event queue, updating ShouldClose() and input state.
    /// Must be called once per frame before any game logic.
    virtual void PollEvents() = 0;

    /// Flush the back buffer to screen.
    /// Once RHI is connected this delegates to the swap chain; until then it is a no-op.
    virtual void Present() = 0;

    /// Release all native resources.
    /// Safe to call even if Init() failed.
    virtual void Shutdown() = 0;

    // ─── State Queries ────────────────────────────────────────────────────────

    /// Returns true once a quit event (OS close button or ESC) has been received.
    [[nodiscard]] virtual bool ShouldClose() const noexcept = 0;

    /// Returns the toolkit-level handle (e.g. SDL_Window* for SDL).
    /// Used internally by platform code. Prefer GetOSNativeHandle() for
    /// passing to graphics backends.
    [[nodiscard]] virtual void*    GetNativeHandle() const noexcept = 0;

    /// Returns a pointer to NativeWindowHandle with OS-level window data:
    /// HWND on Windows, X11 Display + Window on Linux/X11, wl_display +
    /// wl_surface on Wayland, NSWindow* on macOS. Returns nullptr if unavailable.
    /// This keeps SDL/platform details out of application code.
    [[nodiscard]] virtual void*    GetOSNativeHandle() const noexcept { return nullptr; }

    /// Set the window title bar text at runtime.
    virtual void SetTitle(const std::string& title) { (void)title; }

    /// A trusted, window-owned consent prompt. Platforms without one deny capture.
    [[nodiscard]] virtual bool ConfirmMicrophone() { return false; }
    virtual void SetMicrophoneActive(bool active) { (void)active; }
    [[nodiscard]] virtual bool ConfirmWebcam() { return false; }
    virtual void SetWebcamActive(bool active) { (void)active; }

    /// Fill the display, at its own resolution, or go back to a window. A
    /// changed size is reported through the normal resize callback.
    virtual void SetFullscreen(bool fullscreen) { (void)fullscreen; }

    /// Request a client size. Return true if the requested size was reached.
    /// A changed size is reported through the normal resize callback.
    [[nodiscard]] virtual bool SetSize(uint32_t width, uint32_t height) = 0;

    /// Desktop coordinates are unavailable on some compositors.
    virtual bool GetPosition(int&, int&) const noexcept { return false; }
    virtual void SetPosition(int, int) noexcept {}
    virtual void SetBorderless(bool) noexcept {}
    virtual bool IsBorderless() const noexcept { return false; }
    virtual bool SetOpacity(float) noexcept { return false; }
    virtual float Opacity() const noexcept { return 1.0f; }
    virtual bool HasFocus() const noexcept { return false; }

    /// Mark that an RHI swap chain owns presentation for this window.
    /// When true, Present() becomes a no-op — the RHI handles flipping.
    void SetRHIOwnsPresent(bool owns) noexcept { m_RHIOwnsPresent = owns; }

    /// Query whether an RHI swap chain is managing presentation.
    [[nodiscard]] bool IsRHIOwnsPresent() const noexcept { return m_RHIOwnsPresent; }

    /// Current client area width in window units (may differ from WindowDesc after resize).
    [[nodiscard]] virtual uint32_t GetWidth()  const noexcept = 0;

    /// Current client area height in window units (may differ from WindowDesc after resize).
    [[nodiscard]] virtual uint32_t GetHeight() const noexcept = 0;

    /// Sample after PollEvents, even if the OS did not send a logical resize.
    [[nodiscard]] virtual WindowMetrics GetMetrics() const noexcept
    {
        return {GetWidth(), GetHeight(), GetWidth(), GetHeight()};
    }

    /// Register a callback invoked when the window is resized (window units).
    using ResizeCallback = std::function<void(uint32_t width, uint32_t height)>;
    virtual void SetOnResize(ResizeCallback callback) { m_OnResize = std::move(callback); }

    /// Register a callback invoked when OS keyboard focus changes.
    using FocusCallback = std::function<void(bool focused)>;
    virtual void SetOnFocusChanged(FocusCallback callback)
    {
        m_OnFocusChanged = std::move(callback);
    }

protected:
    bool m_RHIOwnsPresent = false; ///< True when an RHI manages presentation.
    ResizeCallback m_OnResize;     ///< Resize callback (set by host).
    FocusCallback m_OnFocusChanged; ///< Focus callback (set by host).
};

} // namespace Saga
