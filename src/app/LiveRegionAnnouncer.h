#pragma once

#include <windows.h>
#include <oleacc.h>

namespace spokenloom::app {

class LiveRegionAnnouncer final {
public:
    using PropertyServicesFactory =
        HRESULT (*)(IAccPropServices** services) noexcept;

    LiveRegionAnnouncer() = default;
    // Optional activation seam keeps the property-service failure path
    // deterministic in tests. Normal application code uses CoCreateInstance.
    explicit LiveRegionAnnouncer(PropertyServicesFactory factory) noexcept
        : propertyServicesFactory_(factory) {}

    LiveRegionAnnouncer(const LiveRegionAnnouncer&) = delete;
    LiveRegionAnnouncer& operator=(const LiveRegionAnnouncer&) = delete;
    ~LiveRegionAnnouncer();

    [[nodiscard]] bool attach(HWND statusControl) noexcept;
    void announce() const noexcept;
    void detach() noexcept;
    [[nodiscard]] bool enabled() const noexcept;

private:
    PropertyServicesFactory propertyServicesFactory_{nullptr};
    IAccPropServices* properties_{nullptr};
    HWND statusControl_{nullptr};
};

} // namespace spokenloom::app
