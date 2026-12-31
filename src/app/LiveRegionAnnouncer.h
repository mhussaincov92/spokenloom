#pragma once

#include <windows.h>
#include <oleacc.h>

namespace spokenloom::app {

class LiveRegionAnnouncer final {
public:
    LiveRegionAnnouncer() = default;
    LiveRegionAnnouncer(const LiveRegionAnnouncer&) = delete;
    LiveRegionAnnouncer& operator=(const LiveRegionAnnouncer&) = delete;
    ~LiveRegionAnnouncer();

    [[nodiscard]] bool attach(HWND statusControl) noexcept;
    void announce() const noexcept;
    void detach() noexcept;
    [[nodiscard]] bool enabled() const noexcept;

private:
    IAccPropServices* properties_{nullptr};
    HWND statusControl_{nullptr};
};

} // namespace spokenloom::app
