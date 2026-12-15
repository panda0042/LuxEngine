#pragma once

#include <chrono>
#include <optional>

namespace AsterRidge {

class AssetWait {
public:
    using Clock = std::chrono::steady_clock;

    bool Expired(bool ready, Clock::time_point now) {
        if (ready)
            start_.reset();
        else if (!start_)
            start_ = now;
        return start_ && now - *start_ > std::chrono::seconds(60);
    }

private:
    std::optional<Clock::time_point> start_;
};

} // namespace AsterRidge
