#include <initguid.h>

#include "LiveRegionAnnouncer.h"

#include <oleacc.h>
#include <uiautomation.h>


namespace spokenloom::app {

LiveRegionAnnouncer::~LiveRegionAnnouncer() {
    detach();
}

bool LiveRegionAnnouncer::attach(HWND statusControl) noexcept {
    detach();
    if (statusControl == nullptr || !IsWindow(statusControl)) {
        return false;
    }

    // Preserve the control handle so announce() can use its MSAA fallback
    // even when the live-region property service is unavailable.
    statusControl_ = statusControl;

    IAccPropServices* properties = nullptr;
    const HRESULT createResult = propertyServicesFactory_ != nullptr
        ? propertyServicesFactory_(&properties)
        : CoCreateInstance(
              CLSID_AccPropServices,
              nullptr,
              CLSCTX_INPROC_SERVER,
              IID_PPV_ARGS(&properties));
    if (FAILED(createResult) || properties == nullptr) {
        if (properties != nullptr) {
            properties->Release();
        }
        return false;
    }

    VARIANT liveSetting{};
    liveSetting.vt = VT_I4;
    liveSetting.lVal = Polite;

    const HRESULT setResult = properties->SetHwndProp(
        statusControl,
        static_cast<DWORD>(OBJID_CLIENT),
        CHILDID_SELF,
        LiveSetting_Property_GUID,
        liveSetting);
    if (FAILED(setResult)) {
        properties->Release();
        return false;
    }

    properties_ = properties;
    return true;
}

void LiveRegionAnnouncer::announce() const noexcept {
    if (statusControl_ == nullptr || !IsWindow(statusControl_)) {
        return;
    }

    if (properties_ != nullptr) {
        NotifyWinEvent(
            EVENT_OBJECT_LIVEREGIONCHANGED,
            statusControl_,
            static_cast<DWORD>(OBJID_CLIENT),
            CHILDID_SELF);
    } else {
        // Retain a useful MSAA fallback if the live-region property could
        // not be installed on this Windows build.
        NotifyWinEvent(
            EVENT_OBJECT_NAMECHANGE,
            statusControl_,
            static_cast<DWORD>(OBJID_CLIENT),
            CHILDID_SELF);
    }
}

void LiveRegionAnnouncer::detach() noexcept {
    if (properties_ != nullptr) {
        if (statusControl_ != nullptr && IsWindow(statusControl_)) {
            const MSAAPROPID propertiesToClear[] = {
                LiveSetting_Property_GUID
            };
            properties_->ClearHwndProps(
                statusControl_,
                static_cast<DWORD>(OBJID_CLIENT),
                CHILDID_SELF,
                const_cast<MSAAPROPID*>(propertiesToClear),
                ARRAYSIZE(propertiesToClear));
        }

        properties_->Release();
        properties_ = nullptr;
    }
    statusControl_ = nullptr;
}

bool LiveRegionAnnouncer::enabled() const noexcept {
    return properties_ != nullptr && statusControl_ != nullptr &&
        IsWindow(statusControl_);
}

} // namespace spokenloom::app
