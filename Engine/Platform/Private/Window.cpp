#include <LuxEngine/Core/Log.hpp>
#include <LuxEngine/Platform/Branding.hpp>
#include <LuxEngine/Platform/Input.hpp>
#include <LuxEngine/Platform/Window.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace LuxEngine {
namespace {
std::unordered_map<SDL_WindowID, Window*>& Windows() {
    static std::unordered_map<SDL_WindowID, Window*> windows;
    return windows;
}
} // namespace

Window::~Window() {
    Shutdown();
}

bool Window::Initialize(const WindowProps& props) {
    if (window_) {
        Log::Error("Window is already initialized");
        return false;
    }

    props_ = props;

    SDL_WindowFlags flags = 0;
    if (props_.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (props_.vulkan) {
#if defined(__APPLE__)
        flags |= SDL_WINDOW_METAL;
#elif defined(__linux__)
        flags |= SDL_WINDOW_VULKAN;
#endif
    }
    if (props_.hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }

    window_ = SDL_CreateWindow(props_.title.c_str(), static_cast<int>(props_.width),
                               static_cast<int>(props_.height), flags);

    if (!window_) {
        Log::Error(std::string("Failed to create SDL3 window: ") + SDL_GetError());
        return false;
    }

    if (!ApplySystemTheme())
        Log::Warn(std::string("Window icon failed: ") + SDL_GetError());
    Windows()[SDL_GetWindowID(window_)] = this;
    isRunning_ = true;
    if (!props_.hidden)
        Log::Info("Window initialized successfully (" + props_.title + ")");
    return true;
}

bool Window::ApplySystemTheme() {
    if (!window_)
        return false;
    const bool dark = SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK;
    const auto theme = dark ? ColorTheme::Dark : ColorTheme::Light;
    // Readback-only viewport windows have no user-facing title bar or icon.
    if (props_.hidden) {
        colorTheme_ = theme;
        return true;
    }
    if (hasWindowIcon_ && theme == colorTheme_)
        return true;
    auto* icon = Branding::CreateWindowIcon(dark);
    const bool applied = icon && SDL_SetWindowIcon(window_, icon);
    SDL_DestroySurface(icon);
    if (applied) {
        colorTheme_ = theme;
        hasWindowIcon_ = true;
    }
    return applied;
}

void Window::Shutdown() {
    if (window_) {
        for (const auto& listener : surfaceReleases_)
            if (const auto release = listener.lock())
                (*release)();
        surfaceReleases_.clear();
        Windows().erase(SDL_GetWindowID(window_));
        SDL_Event release{};
        release.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        release.window.windowID = SDL_GetWindowID(window_);
        Input::ProcessEvent(release);
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    isRunning_ = false;
    presentCallback_ = {};
    hasWindowIcon_ = false;
}

void Window::TrackSurfaceRelease(const Ref<SurfaceRelease>& release) {
    std::erase_if(surfaceReleases_, [](const auto& listener) { return listener.expired(); });
    surfaceReleases_.emplace_back(release);
}

void Window::SetFullscreen(bool fullscreen) {
    if (!window_)
        return;
    SDL_SetWindowFullscreen(window_, fullscreen);
}

bool Window::IsFullscreen() const {
    if (!window_)
        return false;
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
}

bool Window::SetRelativeMouseMode(bool enabled) {
    return window_ && SDL_SetWindowRelativeMouseMode(window_, enabled);
}

bool Window::SetVSync(bool enabled) {
    const auto callback = presentCallback_;
    if (!window_ || !callback)
        return false;
    const auto id = SDL_GetWindowID(window_);
    if (!(*callback)(enabled))
        return false;
    const auto found = Windows().find(id);
    if (found == Windows().end())
        return false;
    found->second->props_.vsync = enabled;
    return true;
}

void Window::PollEvents() {
    if (!window_)
        return;

    const bool dark = SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK;
    if (hasWindowIcon_ && (colorTheme_ == ColorTheme::Dark) != dark)
        ApplySystemTheme();
    SDL_Event event;
    uint32 processed = 0;
    while (processed < MaxEventsPerPoll && SDL_PollEvent(&event)) {
        ++processed;
        if (auto* native = SDL_GetWindowFromEvent(&event)) {
            const auto found = Windows().find(SDL_GetWindowID(native));
            if (found != Windows().end())
                found->second->ProcessEvent(event);
        } else if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_SYSTEM_THEME_CHANGED) {
            // A callback may close another window. Resolve each owner again before dispatch.
            std::vector<SDL_WindowID> ids;
            for (const auto& [id, window] : Windows()) {
                static_cast<void>(window);
                ids.push_back(id);
            }
            for (const auto id : ids)
                if (const auto found = Windows().find(id); found != Windows().end())
                    found->second->ProcessEvent(event);
        } else if (event.type >= SDL_EVENT_GAMEPAD_AXIS_MOTION &&
                   event.type <= SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED) {
            Input::ProcessEvent(event);
        }
    }
}

void Window::ProcessEvent(const SDL_Event& event) {
    const SDL_WindowID currentWindowID = SDL_GetWindowID(window_);
    const auto callback = eventCallback_;
    Input::ProcessEvent(event);
    if (event.type == SDL_EVENT_SYSTEM_THEME_CHANGED) {
        if (!ApplySystemTheme())
            Log::Warn(std::string("Window icon update failed: ") + SDL_GetError());
    } else if (event.type == SDL_EVENT_QUIT) {
        isRunning_ = false;
        if (callback) {
            WindowCloseEvent e;
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        if (event.window.windowID == currentWindowID && callback) {
            WindowFocusEvent e;
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        if (event.window.windowID == currentWindowID && callback) {
            WindowLostFocusEvent e;
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        if (event.window.windowID == currentWindowID) {
            isRunning_ = false;
            if (callback) {
                WindowCloseEvent e;
                (*callback)(e);
            }
        }
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        if (callback) {
            KeyPressedEvent e(static_cast<int32>(event.key.key), event.key.repeat);
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_KEY_UP) {
        if (callback) {
            KeyReleasedEvent e(static_cast<int32>(event.key.key));
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
        if (callback && std::isfinite(event.motion.x) && std::isfinite(event.motion.y)) {
            MouseMovedEvent e(event.motion.x, event.motion.y);
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        if (callback && std::isfinite(event.wheel.x) && std::isfinite(event.wheel.y)) {
            const float sign = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.f : 1.f;
            MouseScrolledEvent e(event.wheel.x * sign, event.wheel.y * sign);
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        if (callback) {
            MouseButtonPressedEvent e(static_cast<int32>(event.button.button));
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        if (callback) {
            MouseButtonReleasedEvent e(static_cast<int32>(event.button.button));
            (*callback)(e);
        }
    } else if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
               event.type == SDL_EVENT_WINDOW_RESIZED ||
               event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED ||
               event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED ||
               event.type == SDL_EVENT_WINDOW_RESTORED) {
        if (event.window.windowID == currentWindowID) {
            int width = 0, height = 0;
            if (SDL_GetWindowSize(window_, &width, &height)) {
                props_.width = static_cast<uint32>(width);
                props_.height = static_cast<uint32>(height);
            }
            if (callback) {
                WindowResizeEvent e(props_.width, props_.height);
                (*callback)(e);
            }
        }
    }
}

bool Window::GetFramebufferSize(uint32& width, uint32& height) const {
    int pixelWidth = 0, pixelHeight = 0;
    if (!window_ || !SDL_GetWindowSizeInPixels(window_, &pixelWidth, &pixelHeight) ||
        pixelWidth < 0 || pixelHeight < 0)
        return false;
    width = static_cast<uint32>(pixelWidth);
    height = static_cast<uint32>(pixelHeight);
    return true;
}

bool Window::SetSize(uint32 width, uint32 height) {
    if (!window_ || width == 0 || height == 0 || width > 16384 || height > 16384)
        return false;
    if (!SDL_SetWindowSize(window_, static_cast<int>(width), static_cast<int>(height)))
        return false;
    SDL_SyncWindow(window_);
    props_.width = width;
    props_.height = height;
    return true;
}

bool Window::IsMinimized() const {
    return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0;
}

bool Window::HasFocus() const {
    return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

float Window::GetDisplayScale() const {
    const float scale = window_ ? SDL_GetWindowDisplayScale(window_) : 0.0f;
    return scale > 0.0f ? scale : 1.0f;
}

uint32 Window::GetWidth() const {
    int width = 0;
    return window_ && SDL_GetWindowSize(window_, &width, nullptr) ? static_cast<uint32>(width)
                                                                  : props_.width;
}

uint32 Window::GetHeight() const {
    int height = 0;
    return window_ && SDL_GetWindowSize(window_, nullptr, &height) ? static_cast<uint32>(height)
                                                                   : props_.height;
}

ColorTheme Window::GetColorTheme() const {
    return colorTheme_;
}

bool Window::HasWindowIcon() const {
    return hasWindowIcon_;
}

bool Window::IsRunning() const {
    return isRunning_;
}

SDL_Window* Window::GetNativeHandle() const {
    return window_;
}

void Window::SetPresentCallback(std::function<bool(bool)> callback) {
    presentCallback_ =
        callback ? CreateRef<std::function<bool(bool)>>(std::move(callback)) : nullptr;
}

bool Window::IsVSync() const {
    return props_.vsync;
}

void Window::SetEventCallback(const EventCallbackFn& callback) {
    eventCallback_ = callback ? CreateRef<EventCallbackFn>(callback) : nullptr;
}

Window::Window() = default;
} // namespace LuxEngine
