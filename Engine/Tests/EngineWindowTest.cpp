#include "EngineTestSupport.hpp"

namespace EngineTests {

void WindowEvents() {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    Check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD), "dummy video initializes");
    Input::Initialize();
    {
        Window window;
        WindowProps props;
        props.title = "LuxEngine window test";
        props.width = 320;
        props.height = 240;
        Check(window.Initialize(props), "window initializes");
        auto* handle = window.GetNativeHandle();
        Check(!window.Initialize() && window.GetNativeHandle() == handle,
              "duplicate initialization preserves window");
        Check(window.GetWidth() == 320 && window.GetHeight() == 240, "initial window dimensions");
        GpuDevice unavailable;
        Check(!unavailable.Initialize(window) && !unavailable.IsReady(),
              "GPU device rejects a window created without Vulkan support");
        Check(SDL_SetWindowSize(handle, 400, 300), "window resizes");
        Check(window.GetWidth() == 400 && window.GetHeight() == 300,
              "window dimensions stay current");

        std::vector<std::pair<float, float>> scrolls;
        window.SetEventCallback([&](Event& event) {
            EventDispatcher dispatcher(event);
            dispatcher.Dispatch<MouseScrolledEvent>([&](const MouseScrolledEvent& scroll) {
                scrolls.emplace_back(scroll.GetXOffset(), scroll.GetYOffset());
                return true;
            });
        });
        SDL_Event wheel{};
        wheel.type = SDL_EVENT_MOUSE_WHEEL;
        wheel.wheel.windowID = SDL_GetWindowID(handle);
        wheel.wheel.x = .5f;
        wheel.wheel.y = -1.25f;
        Check(SDL_PushEvent(&wheel), "normal mouse wheel event queued");
        wheel.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
        wheel.wheel.x = -.5f;
        wheel.wheel.y = 1.25f;
        Check(SDL_PushEvent(&wheel), "flipped mouse wheel event queued");
        window.PollEvents();
        Check(scrolls.size() == 2 && scrolls[0] == std::pair{.5f, -1.25f} &&
                  scrolls[1] == scrolls[0],
              "mouse wheel offsets are consistent for normal and flipped SDL events");
        std::vector<std::pair<float, float>> motionSamples;
        window.SetEventCallback([&](Event& event) {
            EventDispatcher(event).Dispatch<MouseMovedEvent>([&](const MouseMovedEvent& move) {
                motionSamples.emplace_back(move.GetX(), move.GetY());
                return true;
            });
        });
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.windowID = SDL_GetWindowID(handle);
        motion.motion.x = std::numeric_limits<float>::quiet_NaN();
        Check(SDL_PushEvent(&motion), "motion with NaN x queued");
        motion.motion.x = -12.5f;
        motion.motion.y = std::numeric_limits<float>::infinity();
        Check(SDL_PushEvent(&motion), "motion with infinite y queued");
        motion.motion.y = 4.25f;
        Check(SDL_PushEvent(&motion), "valid motion after invalid coordinates queued");
        window.PollEvents();
        Check(motionSamples.size() == 1 && motionSamples.front() == std::pair{-12.5f, 4.25f},
              "invalid mouse coordinates never reach listeners and valid motion resumes once");
        window.SetEventCallback({});

        SDL_Event event{};
        event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        event.window.windowID = SDL_GetWindowID(handle) + 1;
        Check(SDL_PushEvent(&event), "foreign close event queued");
        window.PollEvents();
        Check(window.IsRunning(), "foreign close event ignored");

        event = {};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(handle) + 1;
        event.key.key = SDLK_ESCAPE;
        Check(SDL_PushEvent(&event), "foreign escape event queued");
        window.PollEvents();
        Check(window.IsRunning(), "foreign escape event ignored");

        Check(!Input::BindAction("", LuxKey::A) &&
                  !Input::BindAction("Jump", static_cast<LuxKey>(-1)),
              "invalid action bindings rejected");
        Check(Input::BindAction("Jump", LuxKey::A) && Input::BindAction("Jump", LuxKey::B) &&
                  Input::BindAction("Jump", LuxMouseButton::Left) &&
                  Input::BindAction("Jump", LuxGamepadButton::South),
              "keyboard mouse and gamepad bindings added");
        Check(!Input::BindAction("Jump", LuxKey::A), "duplicate binding rejected");
        event = {};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(handle) + 1;
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "foreign bound key queued");
        window.PollEvents();
        Check(!Input::IsActionDown("Jump"), "foreign key does not trigger action");

        event.key.windowID = SDL_GetWindowID(handle);
        Check(SDL_PushEvent(&event), "bound key queued");
        window.PollEvents();
        Check(Input::IsActionDown("Jump") && Input::WasActionPressed("Jump"), "key action pressed");
        Input::AdvanceFrame();
        Check(Input::IsActionDown("Jump") && !Input::WasActionPressed("Jump"),
              "held action survives frame advance");

        event.key.key = SDLK_B;
        Check(SDL_PushEvent(&event), "alternate key queued");
        event.type = SDL_EVENT_KEY_UP;
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "first key release queued");
        window.PollEvents();
        Check(Input::IsActionDown("Jump") && !Input::WasActionReleased("Jump"),
              "alternate key holds action");

        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = SDL_GetWindowID(handle);
        event.button.button = SDL_BUTTON_LEFT;
        Check(SDL_PushEvent(&event), "bound mouse queued");
        event = {};
        event.type = SDL_EVENT_KEY_UP;
        event.key.windowID = SDL_GetWindowID(handle);
        event.key.key = SDLK_B;
        Check(SDL_PushEvent(&event), "second key release queued");
        window.PollEvents();
        Check(Input::IsActionDown("Jump") && !Input::WasActionReleased("Jump"),
              "mouse holds action after key release");
        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.windowID = SDL_GetWindowID(handle);
        event.button.button = SDL_BUTTON_LEFT;
        Check(SDL_PushEvent(&event), "bound mouse release queued");
        window.PollEvents();
        Check(!Input::IsActionDown("Jump") && Input::WasActionReleased("Jump"),
              "mouse release ends action");
        Input::AdvanceFrame();

        event = {};
        event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        event.gbutton.which = 919;
        event.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
        Check(SDL_PushEvent(&event), "gamepad press queued");
        window.PollEvents();
        Check(Input::IsActionDown("Jump") && Input::WasActionPressed("Jump"),
              "gamepad button triggers action");
        event = {};
        event.type = SDL_EVENT_GAMEPAD_REMOVED;
        event.gdevice.which = 919;
        Check(SDL_PushEvent(&event), "gamepad removal queued");
        window.PollEvents();
        Check(!Input::IsActionDown("Jump") && Input::WasActionReleased("Jump"),
              "gamepad removal releases action");
        Check(Input::UnbindAction("Jump", LuxKey::A) && !Input::UnbindAction("Jump", LuxKey::A) &&
                  Input::ClearAction("Jump"),
              "action bindings can be removed");
        Check(Input::BindAction("Menu", LuxKey::Escape), "escape action bound");
        event = {};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(handle);
        event.key.key = SDLK_ESCAPE;
        Check(SDL_PushEvent(&event), "own escape event queued");
        window.PollEvents();
        Check(window.IsRunning() && Input::WasActionPressed("Menu"),
              "escape belongs to action instead of closing the window");
        Input::ClearAction("Menu");
        Check(Input::BindAction("Focus", LuxKey::A), "focus action bound");
        Check(Input::BindAction("FocusDrag", LuxMouseButton::Left), "focus mouse action bound");
        Check(Input::BindAction("AlternateLayout", LuxKey::Q), "alternate layout action bound");
        event = {};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(handle);
        event.key.scancode = SDL_SCANCODE_A;
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "physical key down queued");
        window.PollEvents();
        Check(Input::IsActionDown("Focus"), "key initially follows the current logical layout");
        Input::AdvanceFrame();
        event.key.key = SDLK_Q;
        event.key.repeat = true;
        Check(SDL_PushEvent(&event), "same physical key repeat with a different layout queued");
        window.PollEvents();
        Check(Input::IsActionDown("Focus") && !Input::IsActionDown("AlternateLayout") &&
                  !Input::WasActionPressed("Focus"),
              "a held physical key keeps its initial action across a layout change");
        event.type = SDL_EVENT_KEY_UP;
        event.key.repeat = false;
        Check(SDL_PushEvent(&event), "same physical key release with a different layout queued");
        window.PollEvents();
        Check(!Input::IsActionDown("Focus") && Input::WasActionReleased("Focus"),
              "the physical key releases its original action even after a layout change");
        Input::AdvanceFrame();
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "first physical key for a shared logical action queued");
        event.key.scancode = SDL_SCANCODE_Q;
        Check(SDL_PushEvent(&event), "second physical key for a shared logical action queued");
        event.type = SDL_EVENT_KEY_UP;
        event.key.scancode = SDL_SCANCODE_A;
        Check(SDL_PushEvent(&event), "first physical key release queued");
        window.PollEvents();
        Check(Input::IsActionDown("Focus") && !Input::WasActionReleased("Focus"),
              "a second physical key mapping to the same action still holds it");
        event.key.scancode = SDL_SCANCODE_Q;
        Check(SDL_PushEvent(&event), "second physical key release queued");
        window.PollEvents();
        Check(!Input::IsActionDown("Focus") && Input::WasActionReleased("Focus"),
              "the last physical key releases the shared logical action");
        Input::ClearAction("AlternateLayout");
        Input::AdvanceFrame();
        SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
        int focusGained = 0, focusLost = 0;
        bool releasedBeforeFocusCallback = false;
        window.SetEventCallback([&](Event& e) {
            EventDispatcher dispatcher(e);
            dispatcher.Dispatch<WindowFocusEvent>([&](WindowFocusEvent& focus) {
                ++focusGained;
                Check(std::string_view(focus.GetName()) == "WindowFocus" &&
                          focus.IsInCategory(EventCategoryApplication) &&
                          !focus.IsInCategory(EventCategoryInput),
                      "focus gain exposes the application event contract");
                return false;
            });
            dispatcher.Dispatch<WindowLostFocusEvent>([&](WindowLostFocusEvent& focus) {
                ++focusLost;
                Check(std::string_view(focus.GetName()) == "WindowLostFocus" &&
                          focus.IsInCategory(EventCategoryApplication) &&
                          !focus.IsInCategory(EventCategoryInput),
                      "focus loss exposes the application event contract");
                Check(!Input::IsActionDown("Focus") && !Input::IsActionDown("FocusDrag"),
                      "focus loss clears held input before the application callback");
                if (focusLost == 1)
                    releasedBeforeFocusCallback =
                        Input::WasActionReleased("Focus") && Input::WasActionReleased("FocusDrag");
                return false;
            });
        });
        event = {};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = SDL_GetWindowID(handle);
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "held key queued");
        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = SDL_GetWindowID(handle);
        event.button.button = SDL_BUTTON_LEFT;
        Check(SDL_PushEvent(&event), "held mouse button queued");
        window.PollEvents();
        Check(Input::IsActionDown("Focus") && Input::IsActionDown("FocusDrag"),
              "keyboard and mouse actions are held before focus changes");
        Input::AdvanceFrame();
        event = {};
        event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        event.window.windowID = SDL_GetWindowID(handle) + 1;
        Check(SDL_PushEvent(&event), "foreign focus loss queued");
        event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        Check(SDL_PushEvent(&event), "foreign focus gain queued");
        window.PollEvents();
        Check(focusGained == 0 && focusLost == 0 && Input::IsActionDown("Focus") &&
                  Input::IsActionDown("FocusDrag") && !Input::WasActionReleased("Focus") &&
                  !Input::WasActionReleased("FocusDrag"),
              "foreign focus events neither reach callbacks nor release this window's input");
        event = {};
        event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        event.window.windowID = SDL_GetWindowID(handle);
        Check(SDL_PushEvent(&event), "focus gain queued");
        window.PollEvents();
        Check(focusGained == 1 && focusLost == 0 && Input::IsActionDown("Focus") &&
                  Input::IsActionDown("FocusDrag"),
              "focus gain reaches its typed callback without clearing held input");
        event = {};
        event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        event.window.windowID = SDL_GetWindowID(handle);
        Check(SDL_PushEvent(&event), "focus loss queued");
        window.PollEvents();
        Check(focusLost == 1 && releasedBeforeFocusCallback,
              "focus loss publishes keyboard and mouse release edges before its callback");
        Input::AdvanceFrame();
        Check(SDL_PushEvent(&event), "repeated focus loss queued");
        window.PollEvents();
        Check(focusLost == 2 && !Input::WasActionReleased("Focus") &&
                  !Input::WasActionReleased("FocusDrag"),
              "repeated focus loss does not synthesize duplicate input releases");
        Input::ClearAction("Focus");
        Input::ClearAction("FocusDrag");

        int moves = 0;
        window.SetEventCallback([&](Event& e) {
            if (e.GetEventType() == EventType::MouseMoved)
                ++moves;
        });
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        constexpr int flood = 10000;
        for (int index = 0; index < flood; ++index) {
            event = {};
            event.type = SDL_EVENT_MOUSE_MOTION;
            event.motion.windowID = SDL_GetWindowID(handle);
            event.motion.x = static_cast<float>(index);
            SDL_PushEvent(&event);
        }
        window.PollEvents();
        Check(moves > 0 && moves <= static_cast<int>(Window::MaxEventsPerPoll),
              "event flood is bounded per poll");
        for (int poll = 0; poll < 8 && moves < flood; ++poll)
            window.PollEvents();
        Check(moves == flood, "flooded events are delivered over later polls");
        window.SetEventCallback({});

        auto captured = CreateRef<int>(7);
        const std::weak_ptr<int> lifetime = captured;
        bool survivedReplacement = false;
        unsigned replacementEvents = 0;
        Window::EventCallbackFn replacement = [&replacementEvents](Event& e) {
            if (e.GetEventType() == EventType::MouseMoved)
                ++replacementEvents;
        };
        window.SetEventCallback([&, keep = std::move(captured)](Event& e) {
            if (!keep || e.GetEventType() != EventType::MouseMoved)
                return;
            const auto* weak = &lifetime;
            auto* survived = &survivedReplacement;
            window.SetEventCallback(replacement);
            *survived = !weak->expired();
        });
        event = {};
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.windowID = SDL_GetWindowID(handle);
        Check(SDL_PushEvent(&event) && SDL_PushEvent(&event),
              "self-replacing event callback queued");
        window.PollEvents();
        Check(survivedReplacement && lifetime.expired() && replacementEvents == 1,
              "replacing an event callback keeps its captures alive until dispatch returns");
        window.SetEventCallback({});

        captured = CreateRef<int>(7);
        const std::weak_ptr<int> presentLifetime = captured;
        survivedReplacement = false;
        window.SetPresentCallback([&, keep = std::move(captured)](bool) {
            if (!keep)
                return false;
            const auto* weak = &presentLifetime;
            auto* survived = &survivedReplacement;
            window.SetPresentCallback({});
            *survived = !weak->expired();
            return true;
        });
        Check(
            window.SetVSync(false) && !window.IsVSync() && survivedReplacement &&
                presentLifetime.expired() && !window.SetVSync(true),
            "a present callback can unregister itself without losing its captures during dispatch");

        event = {};
        event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        event.window.windowID = SDL_GetWindowID(handle);
        Check(SDL_PushEvent(&event), "own close event queued");
        window.PollEvents();
        Check(!window.IsRunning(), "own close event stops window");

        // Selective SDL Window Event Draining Verification:
        // Verify that draining window-specific events for one window drops only that window's
        // events while preserving events destined for other windows and general input events.
        SDL_Window* secondWindow =
            SDL_CreateWindow("Secondary Window", 200, 200, SDL_WINDOW_HIDDEN);
        Check(secondWindow != nullptr, "secondary window created");
        const SDL_WindowID win1Id = SDL_GetWindowID(handle);
        const SDL_WindowID win2Id = SDL_GetWindowID(secondWindow);
        Check(win1Id != 0 && win2Id != 0 && win1Id != win2Id, "distinct window IDs");

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Push window events for both windows and an input key event
        SDL_Event e1{};
        e1.type = SDL_EVENT_WINDOW_RESIZED;
        e1.window.windowID = win1Id;
        e1.window.data1 = 500;
        e1.window.data2 = 400;
        Check(SDL_PushEvent(&e1), "push win1 event");

        SDL_Event e2{};
        e2.type = SDL_EVENT_WINDOW_RESIZED;
        e2.window.windowID = win2Id;
        e2.window.data1 = 600;
        e2.window.data2 = 500;
        Check(SDL_PushEvent(&e2), "push win2 event");

        SDL_Event eKey{};
        eKey.type = SDL_EVENT_KEY_DOWN;
        eKey.key.key = SDLK_SPACE;
        Check(SDL_PushEvent(&eKey), "push key event");

        // Apply selective filter targeting win1Id (identical to DrainWindowEvents)
        SDL_FilterEvents(
            [](void* userdata, SDL_Event* ev) -> bool {
                const SDL_WindowID id = *static_cast<SDL_WindowID*>(userdata);
                if (ev->type >= SDL_EVENT_WINDOW_FIRST && ev->type <= SDL_EVENT_WINDOW_LAST) {
                    if (ev->window.windowID == id)
                        return false;
                }
                return true;
            },
            const_cast<SDL_WindowID*>(&win1Id));

        // Verify win1Id event was dropped, while win2Id and key events remain
        SDL_Event remaining[8]{};
        int count = SDL_PeepEvents(remaining, 8, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
        bool foundWin1 = false;
        bool foundWin2 = false;
        bool foundKey = false;
        for (int i = 0; i < count; ++i) {
            if (remaining[i].type == SDL_EVENT_WINDOW_RESIZED &&
                remaining[i].window.windowID == win1Id)
                foundWin1 = true;
            if (remaining[i].type == SDL_EVENT_WINDOW_RESIZED &&
                remaining[i].window.windowID == win2Id)
                foundWin2 = true;
            if (remaining[i].type == SDL_EVENT_KEY_DOWN && remaining[i].key.key == SDLK_SPACE)
                foundKey = true;
        }
        Check(!foundWin1, "selective drain dropped target window event");
        Check(foundWin2, "selective drain preserved secondary window event");
        Check(foundKey, "selective drain preserved key input event");
        SDL_DestroyWindow(secondWindow);
    }
    for (const bool pollOtherFirst : {false, true}) {
        Window first, second;
        WindowProps props;
        props.hidden = true;
        Check(first.Initialize(props) && second.Initialize(props), "routed windows initialize");
        first.PollEvents();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        int firstEvents = 0, keys = 0, clicks = 0, focus = 0, closes = 0;
        std::vector<std::pair<float, float>> wheelOffsets;
        first.SetEventCallback([&](Event&) { ++firstEvents; });
        second.SetEventCallback([&](Event& event) {
            keys += event.GetEventType() == EventType::KeyPressed;
            clicks += event.GetEventType() == EventType::MouseButtonPressed;
            focus += event.GetEventType() == EventType::WindowLostFocus;
            closes += event.GetEventType() == EventType::WindowClose;
            EventDispatcher dispatcher(event);
            dispatcher.Dispatch<MouseScrolledEvent>([&](const MouseScrolledEvent& wheel) {
                wheelOffsets.emplace_back(wheel.GetXOffset(), wheel.GetYOffset());
                return true;
            });
        });
        Window closed;
        Check(closed.Initialize(props), "window for a stale event initializes");
        const auto closedId = SDL_GetWindowID(closed.GetNativeHandle());
        closed.Shutdown();
        const auto target = SDL_GetWindowID(second.GetNativeHandle());
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = target;
        event.key.key = SDLK_A;
        Check(SDL_PushEvent(&event), "routed key queued");
        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = target;
        event.button.button = SDL_BUTTON_LEFT;
        Check(SDL_PushEvent(&event), "routed click queued");
        event = {};
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.windowID = closedId;
        event.wheel.y = 1;
        Check(SDL_PushEvent(&event), "wheel event for a closed window queued");
        event.wheel.windowID = target;
        event.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
        event.wheel.x = std::numeric_limits<float>::quiet_NaN();
        event.wheel.y = 0;
        Check(SDL_PushEvent(&event), "invalid horizontal wheel event queued");
        event.wheel.x = 0;
        event.wheel.y = std::numeric_limits<float>::infinity();
        Check(SDL_PushEvent(&event), "invalid vertical wheel event queued");
        event.wheel.x = -.25f;
        event.wheel.y = 0;
        Check(SDL_PushEvent(&event), "horizontal wheel event queued for the second window");
        for (const auto type : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_CLOSE_REQUESTED}) {
            event = {};
            event.type = type;
            event.window.windowID = target;
            Check(SDL_PushEvent(&event), "routed window event queued");
        }
        if (pollOtherFirst)
            first.PollEvents();
        second.PollEvents();
        Check(first.IsRunning() && !second.IsRunning() && firstEvents == 0 && keys == 1 &&
                  clicks == 1 && focus == 1 && closes == 1,
              "poll order does not lose or misroute another window's input and close events");
        Check(wheelOffsets.size() == 1 && wheelOffsets[0] == std::pair{.25f, 0.f},
              "only valid wheel offsets from the addressed live window are delivered");
    }
    Input::Shutdown();
    SDL_Quit();
}

} // namespace EngineTests
